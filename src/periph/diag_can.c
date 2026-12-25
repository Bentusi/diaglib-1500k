/****************************************************************################################**
 * Filename:   diag_can.c
 * Purpose:    LS2K1500 CAN 控制器（6 通道）寄存器诊断：标准模式为主视图，扩展模式为模式切换视图。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R2.1 / R2.2 / R2.3 的芯片寄存器覆盖面扩展（合同未列 CAN；诊断不得把控制器留在复位态，见本文件注释）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 *
 * 需求对应与硬件约束：
 *   - R2.1/R2.2/R2.3 要求对芯片寄存器做初值、读写和运行期基准检查，但 CAN 控制器有一个
 *     特殊约束：进入复位模式（cr bit0）或改写模式寄存器（cmr）都会影响正在工作的总线。
 *     因此标准模式表只把 cr（比较时不看复位位）、acr、btr0/btr1 作为运行期基准；
 *     sr/ir 等实时状态不参与比对，避免把总线活动误报为位翻转。
 *   - 扩展模式与标准模式复用同一组偏移，通过 cmr bit7 切换，属于“模式切换视图”
 *     （同一地址在不同模式下代表不同寄存器）。它只在 BOOT 阶段保存原值、切换模式、
 *     执行诊断，结束后逐项恢复，绝不在运行阶段切换，也不把它列入周期基准。
 *   - 历史问题：旧实现结束后停在复位模式（cr=1），等于把 CAN 留在不可通信状态；
 *     本实现先恢复 cmr 再恢复 cr 原值，保证业务接管时控制器状态不变。
 *   - 六个通道通过基地址换算，超出范围返回 ERR_DIAG_RANGE，由调度层按板级允许通道列表裁剪。
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

#define CAN_CHANNEL_MAX      (6)

/* can寄存器描述
 * CYCLE_READ 项：控制 cr（比较时已排除 bit0 复位位）、验收码 acr、波特率 btr0/btr1，
 * 均为初始化写入后运行期固定的配置；sr/ir 随总线状态实时变化，不比对。 */
/* 标准模式寄存器表：每项包含默认值/比较位/偏移/位宽/诊断标志/保留字段。 */
static reg_t can_standard_reg[] = {
    {"cr", 0x01, 0x000, 0x000000000000000e, 8, INIT_VALUE | KEEP_RO | CYCLE_READ, 0}, /* 请求位（初始化/冻结）写模板会改变控制器状态且板测写不进，只读比对 */
    {"cmr", 0x00, 0x001, 0x000000000000009f, 8, NO_NEED_DIAG, 0},
    {"sr", 0x3c, 0x002, 0x00000000000000ff, 8, INIT_VALUE, 0}, /* 手册 §15.2.3 复位 0x00；0x3C 为控制器完成初始化后的运行基准 [上板复测] */
    {"ir", 0x00, 0x003, 0x000000000000001f, 8, INIT_VALUE, 0},
    {"acr", 0x00, 0x004, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"amr", 0x00, 0x005, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"btr0", 0x00, 0x006, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"btr1", 0x00, 0x007, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"ocr", 0x00, 0x008, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
};
#define CAN_STANDARD_REG_SIZE (sizeof(can_standard_reg) / sizeof(can_standard_reg[ 0 ]))

/* can扩展寄存器描述
 * 同 uart_clk：本组是扩展模式的模式切换视图，基准快照按普通偏移直读、不切模式，
 * 因此整组不标 CYCLE_READ（扩展模式本身由 BOOT 阶段的 diag_can_reg 切换并还原）。
 *
 * 偏移与复位值已按《龙芯2K1500处理器用户手册 V1.0》§15.2/§15.3 核对：
 *   MOD=0x00（手册复位 0x01）、SR=0x02（复位 0x00）、EMLR=0x0D（复位 0x60，表值一致）、
 *   RXERR/TXERR=0x0E/0x0F（手册复位 0x60，表值按 CAN 初始化后的运行基准记 0）。
 * 注意 INIT_VALUE 比较的是"引导/业务初始化该控制器之后"的运行基准：
 *   若上电诊断先于 CAN 初始化执行，SR/MOD 会读到复位值而与表基准不符——
 *   上板首轮请用 diag_reg_baseline_capture 复测确认，必要时把 defaultv 改回复位值。 */
static reg_t can_extended_reg[] = {
    {"ext_mod", 0x05, 0x000, 0x00000000000000c0, 8, INIT_VALUE | READ_WRITE, 0}, /* 2026-12 板测：bit4 写 1 回读 0（0x50→0x40，PeliCAN MOD 的 AFM 位需先置初始化方可写），模板比较剔除 bit4 */
    {"ext_cmr", 0x00, 0x001, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"ext_sr", 0x0c, 0x002, 0x00000000000000ff, 8, INIT_VALUE, 0},
    {"ext_ir", 0x00, 0x003, 0x00000000000000ff, 8, INIT_VALUE, 0},
    {"ext_ier", 0x00, 0x004, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"ext_btr0", 0x00, 0x006, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"ext_btr1", 0x00, 0x007, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"ext_ocr", 0x00, 0x008, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"ext_arbitrat", 0x00, 0x00b, 0x000000000000001f, 8, INIT_VALUE, 0},
    {"ext_emlr", 0x60, 0x00d, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"ext_rxerr", 0x00, 0x00e, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"ext_txerr", 0x00, 0x00f, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"ext_rmcr", 0x00, 0x01d, 0x00000000000000ff, 8, INIT_VALUE, 0},
};
#define CAN_EXTENDED_REG_SIZE (sizeof(can_extended_reg) / sizeof(can_extended_reg[ 0 ]))

static uint64_t can_base(uint64_t ch)
{
    return (ch >= CAN_CHANNEL_MAX) ? 0 : (uint64_t)(PCI_ADDR(2, 0) + 0x1000ULL + 0x100ULL * ch);
}

/**
 * CAN 寄存器诊断。
 *
 * 旧实现无论是否周期诊断都会：CR=1（进复位）→ CMR=0x80（切扩展模式）→ 诊断扩展表 →
 * 最后再 CR=1 收尾。也就是说跑一次诊断就把 CAN 留在复位态、模式被改掉，
 * 这正是"运行诊断改动外设导致应用异常"的实例。本实现：
 *   - RUN 阶段只诊断标准表里标了 CYCLE_READ 的寄存器，纯只读，不做任何写；
 *   - BOOT 阶段做扩展表诊断，并且进模式前保存 CR/CMR、结束后逐项恢复。
 */

/*
 * CAN 通道寄存器诊断入口：
 *   - RUN 阶段：只对标准表中带 CYCLE_READ 标记的项做只读基准比对，不写寄存器；
 *   - BOOT 阶段：先检查标准表，然后备份 cr/cmr，进入复位模式、切到扩展模式诊断扩展表，
 *     最后按原值恢复 cmr 和 cr（不能只把复位位清掉，否则业务配置会被改）。
 * 返回映射后的 CAN 标准/扩展错误码；通道非法返回 ERR_DIAG_RANGE。
 */
int diag_can_reg(uint64_t ch, diag_phase_t phase)
{
    uint64_t base = can_base(ch);
    uint8_t  orig_cr, orig_cmr;
    int      ret;

    if (base == 0)
    {
        return ERR_DIAG_RANGE;
    }

    ret = diag_map_reg_err(peripheral_diag(base, can_standard_reg, CAN_STANDARD_REG_SIZE, phase), ERR_CAN_STANDARD_REG_INIT_VAL,
                           ERR_CAN_STANDARD_REG_WR);
    if (ret != 0)
    {
        return ret;
    }

    if (phase != DIAG_PHASE_BOOT)
    {
        return 0;
    }

    orig_cr  = (uint8_t)readb(base + 0x0);
    orig_cmr = (uint8_t)readb(base + 0x1);

    writeb(1, base + 0x0);        /* 进入复位模式才能改 CMR */
    writeb(0x80, base + 0x1);     /* 切扩展模式 */

    ret = diag_map_reg_err(peripheral_diag(base, can_extended_reg, CAN_EXTENDED_REG_SIZE, phase),
                           ERR_CAN_EXTENDED_REG_INIT_VAL, ERR_CAN_EXTENDED_REG_WR);

    writeb(orig_cmr, base + 0x1); /* 恢复模式寄存器 */
    writeb(orig_cr, base + 0x0);  /* 恢复控制寄存器（旧实现漏了，停在复位态） */

    return ret;
}

/* ---- 寄存器组描述 ----
 * can_extended 与 can 同基址，靠 CMR(bit7) 切视图，故用 GRP_ALT 标明模式寄存器。
 * 注册表里模式切换视图排在主视图之后，基准采集按普通偏移直读，不会误切模式。
 */

const diag_reg_group_t diag_grp_can = GRP("can", CAN_CHANNEL_MAX, can_base, can_standard_reg, CAN_STANDARD_REG_SIZE);

const diag_reg_group_t diag_grp_can_extended = GRP_ALT("can_extended", CAN_CHANNEL_MAX, can_base, can_extended_reg,
                                                       CAN_EXTENDED_REG_SIZE, "can", 0x1, 0x80, 0x80);
