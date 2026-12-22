/****************************************************************################################**
 * Filename:   diag_emmc.c
 * Purpose:    LS2K1500 eMMC 控制器寄存器诊断。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R12.1 板载 eMMC 控制器配置自检（与 SDIO 独立成表、独立协商）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

/* emmc寄存器描述（CYCLE_READ 口径与 sdio 一致） */
static reg_t emmc_reg[] = {
    {"emmc_con", 0x00000002, 0x000, 0x0000000000000001, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    /* 低 10 位是运行期可调分频，不参与周期比对；bit31 才是必须保持的开关位 */
    {"emmc_pre", 0x80000002, 0x004, 0x0000000080000000, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"emmc_cmd_arg", 0x00000000, 0x008, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"emmc_cmd_con", 0x00000000, 0x00c, 0x000000000007f7ff, 32, INIT_VALUE | READ_WRITE, 0},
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

static uint64_t emmc_base(uint64_t ch)
{
    (void)ch;
    return PCI_ADDR(28, 0);
}

int diag_emmc_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(emmc_base(ch), emmc_reg, EMMC_REG_SIZE, phase), ERR_EMMC_REG_INIT_VAL,
                            ERR_EMMC_REG_WR);
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_emmc = GRP("emmc", 1, emmc_base, emmc_reg, EMMC_REG_SIZE);
