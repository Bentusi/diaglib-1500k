/****************************************************************################################**
 * Filename:   diag_uart.c
 * Purpose:    LS2K1500 UART（11 通道 16550 兼容）寄存器诊断：分频寄存器组是 DLAB=1 的模式切换视图。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R8.1 UART 控制器配置自检（11 通道 + uart_clk 分频模式切换视图）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 *
 * 需求对应与硬件约束：
 *   芯片共有 11 个 16550 兼容串口；通道 0 位于内部地址区，其余通道走南桥 PCI 窗口。
 *   主视图 uart_reg 的周期基准只包含初始化后不再变化的模式/流控位（IER/LCR/MCR），
 *   比较范围排除 DLAB 位；运行期业务重配波特率时会短暂打开 DLAB 窗口，约定此时需暂停
 *   本时间片或由业务在重配前处理，否则可能产生一次基准失配。
 *   分频寄存器组 uart_clk 是 DLAB=1 时的模式切换视图：基准快照按普通偏移直读、不切模式，
 *   所以整组不标 CYCLE_READ；分频值只在 BOOT 阶段保存/恢复 LCR 后做写回自检，
 *   运行阶段绝不写 LCR，避免影响正在收发的串口。
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

/* 《龙芯2K1500处理器用户手册 V1.0》§14.1：12 个 UART 接口 / 13 个控制器。
   通道 0 是 node 侧控制器（0x1FE001E0）；通道 1~11 对应 APB UART 编号 0x1~0xB
   （表 14-1 [12:08] 编号），落在 APB 窗口 +ch*0x100。原 dev_diags 覆盖集只有
   uart0~uart10，手册核对后补齐 uart11。 */
#define UART_CHANNEL_MAX     (12) /* uart0~uart11 */

/* uart寄存器描述（16550A 兼容，偏移与复位值已按手册 §14.4 核对：
 *   IIR 复位 0xC1、FCR 复位 0xC0、LCR 复位 0x03，其余 0x00）
 * CYCLE_READ 项的口径：这些是初始化写入后运行期不再改动的模式/流控位。
 *   IER 只在 DLAB=0 视图下有效，参与比较的位为 0x0F，已排除高 4 位；
 *   2026-12 目标板实测：控制台固件会把 IER 配成 0x5（开接收中断），初值是纯环境
 *   状态，写死 0x0 做 INIT 比对必然误报，故 IER 去掉 INIT_VALUE，只留写自检与
 *   上电收尾重采的运行期基线；
 *   LCR 的比较位 0x7F 天然排除 bit7 DLAB，业务重配波特率（置 DLAB）期间会短暂失配，
 *   因此约定：运行期波特率不得重配（需重配时由业务暂停该时间片）。
 *   IIR/LSR/MSR/DAT 随收发实时变化，不做基准比对。
 * 注：手册 §14.2 的 RFC/TFC 是 node 段 0x1FE00100 处仅对 UART0 有效的两个
 *   新增计数器，不属于"通道基址+偏移"模型（MISC UART 内部寄存器只有 [07:00]），
 *   原先按通道内 0x100/0x104 登记会在南桥通道落到下一通道槽位，已删除；
 *   如需诊断 UART0 的 FIFO 计数，应单独按绝对地址登记。 */
static reg_t uart_reg[] = {
    {"DAT", 0x0000000000000000, 0x000, 0x00000000000000FF, 8, NO_NEED_DIAG, 0},
    {"IER", 0x0000000000000000, 0x001, 0x000000000000000F, 8, READ_WRITE | CYCLE_READ, 0},
    {"IIR", 0x00000000000000C1, 0x002, 0x000000000000000F, 8, NO_NEED_DIAG, 0},
    {"FCR", 0x00000000000000C0, 0x002, 0x00000000000000FE, 8, INIT_VALUE, 0},
    {"LCR", 0x0000000000000003, 0x003, 0x000000000000007F, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"MCR", 0x0000000000000000, 0x004, 0x000000000000001F, 8, READ_WRITE | CYCLE_READ, 0}, /* 手册表 14-8：bit4 Loop/bit3 OUT2/bit2 OUT1/bit1 RTSC/bit0 DTRC 均可写，7:5 保留不参与比较；内部环回诊断要写本寄存器，必须标 READ_WRITE */
    {"LSR", 0x0000000000000000, 0x005, 0x00000000000000FF, 8, NO_NEED_DIAG, 0},
    {"MSR", 0x0000000000000000, 0x006, 0x00000000000000FF, 8, NO_NEED_DIAG, 0}};
#define UART_REG_SIZE (sizeof(uart_reg) / sizeof(uart_reg[ 0 ]))

/* uart时钟寄存器描述
 * 本组是 DLAB=1 模式切换视图（见 g_reg_groups 的 GRP_ALT），而基准快照按普通偏移直读、
 * 不做模式切换，故整组不标 CYCLE_READ：否则读到的是 DAT/IER 等别名内容，
 * 运行期比对必然误报。分频值改由 BOOT 阶段的写回自检覆盖。 */
static reg_t uart_clk_reg[] = {
    {"DLL1", 0x0000000000000000, 0x00, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE, 0},
    {"DLL2", 0x0000000000000000, 0x01, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE, 0},
    {"DLL3", 0x0000000000000000, 0x02, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE, 0},
};
#define UART_CLK_REG_SIZE (sizeof(uart_clk_reg) / sizeof(uart_clk_reg[ 0 ]))

static uint64_t uart_base(uint64_t ch)
{
    if (ch >= UART_CHANNEL_MAX)
        return 0;
    return (ch == 0) ? TO_UNCAC(0x1fe001e0) : TO_UNCAC(PCI_ADDR(2, 0) | (ch << 8));
}

/**
 * UART 寄存器诊断。
 *
 * 旧实现无条件把 LCR 的 DLAB 位置起来访问分频寄存器组、再清掉。周期跑这个会把正在收发
 * 的串口的波特率寄存器窗口打开（且用的是"清位"而不是"还原原值"），对通信业务是实打实的风险。
 * 本实现：RUN 阶段绝不写 LCR（只按基准读比对 uart_reg 里标了 CYCLE_READ 的寄存器）；
 * BOOT 阶段按原值保存/恢复 LCR 后再诊断分频寄存器组。
 */

int diag_uart_reg(uint64_t ch, diag_phase_t phase)
{
    uint64_t base = uart_base(ch);
    uint8_t  orig_lcr;
    int      ret;

    if (base == 0)
    {
        return ERR_DIAG_RANGE;
    }

    ret = diag_map_reg_err(peripheral_diag(base, uart_reg, UART_REG_SIZE, phase), ERR_UART_REG_INIT_VAL, ERR_UART_REG_WR);
    if ((ret != 0) || (phase != DIAG_PHASE_BOOT))
    {
        return ret;
    }

    /* BOOT 阶段才打开分频窗口：先保存 LCR（含 DLAB 原值），再置 DLAB，测完精确还原。 */
    orig_lcr = (uint8_t)readb(base + 0x03);
    writeb((uint8_t)(orig_lcr | 0x80), base + 0x03); /* 打开分频寄存器窗口 */

    ret = diag_map_reg_err(peripheral_diag(base, uart_clk_reg, UART_CLK_REG_SIZE, phase), ERR_UART_CLK_REG_INIT_VAL,
                           ERR_UART_CLK_REG_WR);

    writeb(orig_lcr, base + 0x03); /* 精确还原，而不是无条件清 DLAB：避免改变业务波特率窗口 */

    return ret;
}

/* ---- 寄存器组描述 ----
   uart_clk 与 uart 同基址，靠 LCR(bit7 DLAB) 切视图。 */

/* 主视图按 11 通道注册；模式切换视图同基址，通过模式寄存器 LCR bit7 切换。 */
const diag_reg_group_t diag_grp_uart = GRP("uart", UART_CHANNEL_MAX, uart_base, uart_reg, UART_REG_SIZE);

const diag_reg_group_t diag_grp_uart_clk = GRP_ALT("uart_clk", UART_CHANNEL_MAX, uart_base, uart_clk_reg,
                                                   UART_CLK_REG_SIZE, "uart", 0x3, 0x80, 0x80);
