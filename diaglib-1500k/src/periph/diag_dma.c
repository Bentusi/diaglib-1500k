/****************************************************************################################**
 * Filename:   diag_dma.c
 * Purpose:    LS2K1500 DMA 控制器（PCI dev30 fn0）寄存器诊断。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R2.1 / R2.2 / R2.3 的芯片寄存器覆盖面扩展（合同外设清单未列 DMA，属“寄存器读写检测”范围）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

#define DMA_CHANNEL_MAX      (1)

/* dma寄存器描述 */
static reg_t dma_reg[] = {
    {"version", 0x0000000000040010, 0x0000, 0x0000ffffffffffff, 64, INIT_VALUE | CYCLE_READ, 0},
    {"int_cfg", 0x0000000000000000, 0x0010, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"int_sts", 0x0000000000000000, 0x0014, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"rst", 0x0000000000000000, 0x0018, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"rng_base0", 0x0000000000000000, 0x0100, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"ptr0", 0x0000000000000000, 0x0108, 0x00000000ffff0000, 32, INIT_VALUE, 0},
    {"overtime0", 0x0000000000000000, 0x010c, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"ctrl0", 0x0000000000000000, 0x0110, 0x00000000fffffffe, 32, INIT_VALUE | READ_WRITE, 0},
    {"rng_base1", 0x0000000000000000, 0x0120, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"ptr1", 0x0000000000000000, 0x0128, 0x00000000ffff0000, 32, INIT_VALUE, 0},
    {"overtime1", 0x0000000000000000, 0x012c, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"ctrl1", 0x0000000000000000, 0x0130, 0x00000000fffffffe, 32, INIT_VALUE | READ_WRITE, 0},
    {"rng_base2", 0x0000000000000000, 0x0140, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"ptr2", 0x0000000000000000, 0x0148, 0x00000000ffff0000, 32, INIT_VALUE, 0},
    {"overtime2", 0x0000000000000000, 0x014c, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"ctrl2", 0x0000000000000000, 0x0150, 0x00000000fffffffe, 32, INIT_VALUE | READ_WRITE, 0},
    {"rng_base3", 0x0000000000000000, 0x0160, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"ptr3", 0x0000000000000000, 0x0168, 0x00000000ffff0000, 32, INIT_VALUE, 0},
    {"overtime3", 0x0000000000000000, 0x016c, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"ctrl3", 0x0000000000000000, 0x0170, 0x00000000fffffffe, 32, INIT_VALUE | READ_WRITE, 0},
};
#define DMA_REG_SIZE (sizeof(dma_reg) / sizeof(dma_reg[ 0 ]))

static uint64_t dma_base(uint64_t ch)
{
    (void)ch;
    return PCI_ADDR(30, 0);
}

int diag_dma_reg(uint64_t ch, diag_phase_t phase)
{
    uint64_t base = dma_base(ch);
    if (base == 0)
    {
        return ERR_DIAG_RANGE;
    }
    return diag_map_reg_err(peripheral_diag(base, dma_reg, DMA_REG_SIZE, phase), ERR_DMA_REG_INIT_VAL, ERR_DMA_REG_WR);
}

/* ---- 寄存器组描述（供注册表、基线快照、主机模型使用）---- */

const diag_reg_group_t diag_grp_dma = GRP("dma", DMA_CHANNEL_MAX, dma_base, dma_reg, DMA_REG_SIZE);
