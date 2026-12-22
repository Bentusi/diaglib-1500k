/****************************************************************################################**
 * Filename:   diag_sdio.c
 * Purpose:    LS2K1500 SDIO 控制器寄存器诊断。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R12.1 SDIO 控制器配置自检（可插拔卡座视图）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

/* sdio寄存器描述
 * CYCLE_READ 项：控制器总开关 sdi_con、分频 sdi_pre、中断使能、块大小与 DLL/延迟链配置，
 * 这些在介质初始化后固定；cmd_arg/cmd_con/rsp 寄存器/dat 通道/fifo_sta/int_mask 随每次命令变化，不比对。 */
static reg_t sdio_reg[] = {
    {"sdi_con", 0x00000002, 0x000, 0x0000000000000001, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    /* 低 10 位是运行期可调分频，不参与周期比对；bit31 才是必须保持的开关位 */
    {"sdi_pre", 0x80000002, 0x004, 0x0000000080000000, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"sdi_cmd_arg", 0x00000000, 0x008, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"sdi_cmd_con", 0x00000000, 0x00c, 0x000000000007f7ff, 32, INIT_VALUE | READ_WRITE, 0},
    {"sdi_cmd_sta", 0x000000ff, 0x010, 0x0000000000007fff, 32, NO_NEED_DIAG, 0},
    {"sdi_rsp0", 0x00000000, 0x014, 0x00000000ffffffff, 32, INIT_VALUE, 0},
    {"sdi_rsp1", 0x00000000, 0x018, 0x00000000ffffffff, 32, INIT_VALUE, 0},
    {"sdi_rsp2", 0x00000000, 0x01c, 0x00000000ffffffff, 32, INIT_VALUE, 0},
    {"sdi_rsp3", 0x00000000, 0x020, 0x00000000ffffffff, 32, INIT_VALUE, 0},
    {"sdi_dtimer", 0x00000000, 0x024, 0x000000000fffffff, 32, NO_NEED_DIAG, 0},
    {"sdi_bsize", 0x00000000, 0x028, 0x0000000000000fff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"sdi_dat_con", 0x00000000, 0x02c, 0x00000000001fcfff, 32, INIT_VALUE | READ_WRITE, 0},
    {"sdi_dat_cnt", 0x00000000, 0x030, 0x0000000000ffffff, 32, INIT_VALUE, 0},
    {"sdi_dat_sta", 0x00000800, 0x034, 0x000000000001fffc, 32, INIT_VALUE, 0},
    {"sdi_fifo_sta", 0x00000480, 0x038, 0x0000000000000fff, 32, INIT_VALUE, 0},
    {"sdi_int_mask", 0x00000000, 0x03c, 0x00000000000003ff, 32, NO_NEED_DIAG, 0},
    {"sdi_dat", 0x00000000, 0x040, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"sdi_int_en", 0x00000000, 0x064, 0x00000000000003ff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"dll_master_val", 0x00000000, 0x0f0, 0x00000000000001ff, 32, INIT_VALUE, 0},
    {"dll_con", 0x00000000, 0x0f4, 0x0000000003ffffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"param_delay", 0x00000000, 0x0f8, 0x000000000000ffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"sdio_emmc_sel", 0x00000000, 0x0fc, 0x0000000000000003, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
};
#define SDIO_REG_SIZE (sizeof(sdio_reg) / sizeof(sdio_reg[ 0 ]))

static uint64_t sdio_base(uint64_t ch)
{
    (void)ch;
    return PCI_ADDR(28, 1);
}

int diag_sdio_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(sdio_base(ch), sdio_reg, SDIO_REG_SIZE, phase), ERR_SDIO_REG_INIT_VAL,
                            ERR_SDIO_REG_WR);
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_sdio = GRP("sdio", 1, sdio_base, sdio_reg, SDIO_REG_SIZE);
