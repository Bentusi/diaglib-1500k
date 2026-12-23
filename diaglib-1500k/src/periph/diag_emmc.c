/****************************************************************################################**
 * Filename:   diag_emmc.c
 * Purpose:    LS2K1500 eMMC 控制器寄存器诊断。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R12.1 板载 eMMC 控制器配置自检（与 SDIO 独立成表、独立协商）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 *
 * 需求对应与硬件约束：
 *   eMMC 与 SDIO 共用同一类控制器设计，但两者是独立硬件实例（不同 PCI 功能号）、
 *   独立板级能力位，因此拆成两个文件、两张表，避免一块板只焊其中一种介质时被误报。
 *   运行期基准只保留控制器开关、分频开关位、块大小、中断使能、DLL/延迟参数等
 *   “介质初始化后固定”的配置；命令参数/响应/数据/状态随每次读写变化，不参与比对。
 *   分频寄存器低 10 位可在运行期调整，比较范围只保留 bit31 开关位，避免把合法调频误报。
 *   本文件只做寄存器级检查，真实介质读写由功能级诊断在 BOOT 阶段单独验证。
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

/* eMMC 寄存器描述：字段依次为名字、默认值、偏移、比较位、位宽、诊断标志和保留字段。 */
static reg_t emmc_reg[] = {
    {"emmc_con", 0x00000002, 0x000, 0x0000000000000001, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    /* 低 10 位是运行期可调分频，不参与周期比对；bit31 才是必须保持的开关位 */
    {"emmc_pre", 0x80000002, 0x004, 0x0000000080000000, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"emmc_cmd_arg", 0x00000000, 0x008, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"emmc_cmd_con", 0x00000000, 0x00c, 0x000000000007f7ff, 32, INIT_VALUE | KEEP_RO, 0}, /* 命令寄存器：同 sdi_cmd_con，写模板会触发真实命令 */
    {"emmc_cmd_sta", 0x000000ff, 0x010, 0x0000000000007fff, 32, NO_NEED_DIAG, 0},
    {"emmc_rsp0", 0x00000000, 0x014, 0x00000000ffffffff, 32, INIT_VALUE, 0},
    {"emmc_rsp1", 0x00000000, 0x018, 0x00000000ffffffff, 32, INIT_VALUE, 0},
    {"emmc_rsp2", 0x00000000, 0x01c, 0x00000000ffffffff, 32, INIT_VALUE, 0},
    {"emmc_rsp3", 0x00000000, 0x020, 0x00000000ffffffff, 32, INIT_VALUE, 0},
    {"emmc_dtimer", 0x00000000, 0x024, 0x000000000fffffff, 32, NO_NEED_DIAG, 0},
    {"emmc_bsize", 0x00000000, 0x028, 0x0000000000000fff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"emmc_dat_con", 0x00000000, 0x02c, 0x00000000001fcfff, 32, INIT_VALUE | READ_WRITE, 0},
    {"emmc_dat_cnt", 0x00000000, 0x030, 0x0000000000ffffff, 32, INIT_VALUE, 0},
    {"emmc_dat_sta", 0x00000800, 0x034, 0x000000000001fffc, 32, INIT_VALUE, 0},
    {"emmc_fifo_sta", 0x00000480, 0x038, 0x0000000000000fff, 32, INIT_VALUE, 0},
    {"emmc_int_mask", 0x00000000, 0x03c, 0x00000000000003ff, 32, NO_NEED_DIAG, 0},
    {"emmc_dat", 0x00000000, 0x040, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"emmc_int_en", 0x00000000, 0x064, 0x00000000000003ff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"dll_master_val", 0x00000000, 0x0f0, 0x00000000000001ff, 32, INIT_VALUE, 0},
    {"dll_con", 0x00000000, 0x0f4, 0x0000000003ffffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"param_delay", 0x00000000, 0x0f8, 0x000000000000ffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"sdio_emmc_sel", 0x00000000, 0x0fc, 0x0000000000000003, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
};
#define EMMC_REG_SIZE (sizeof(emmc_reg) / sizeof(emmc_reg[ 0 ]))

/* eMMC 控制器基址：PCI 设备 28、功能 0；单实例，忽略通道号。 */
static uint64_t emmc_base(uint64_t ch)
{
    (void)ch;
    return PCI_ADDR(28, 0);
}

/* eMMC 寄存器诊断入口：按阶段执行初值/读写或周期基准，并映射为 eMMC 专属错误码。 */
int diag_emmc_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(emmc_base(ch), emmc_reg, EMMC_REG_SIZE, phase), ERR_EMMC_REG_INIT_VAL,
                            ERR_EMMC_REG_WR);
}

/* ---- 寄存器组描述：单独登记为 emmc 组，供调度器与能力协商使用 ---- */

const diag_reg_group_t diag_grp_emmc = GRP("emmc", 1, emmc_base, emmc_reg, EMMC_REG_SIZE);
