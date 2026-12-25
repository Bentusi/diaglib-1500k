/****************************************************************################################**
 * Filename:   diag_dma.c
 * Purpose:    LS2K1500 DMA 控制器（PCI dev30 fn0）寄存器诊断。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R2.1 / R2.2 / R2.3 的芯片寄存器覆盖面扩展（合同外设清单未列 DMA，属“寄存器读写检测”范围）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 *
 * 需求对应与硬件约束：
 *   DMA 控制器包含 4 个独立通道，每通道有地址范围、超时、控制寄存器；诊断把
 *   version（只读版本号）标为周期基准，其余控制/范围寄存器做上电初值与读写检查，
 *   中断状态寄存器不参与比对（随传输实时变化）。
 *   上电写模板后必须恢复原值，避免改变业务 DMA 配置；运行期只读版本号基准，不触发
 *   任何 DMA 传输或改写控制位。基址按 PCI 设备号 30、功能号 0 换算。
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

#define DMA_CHANNEL_MAX      (1)

/*
 * DMA 寄存器描述：前段为全局控制/版本，后段按 4 个通道重复“范围基址/指针/超时/控制”；
 * 64 位寄存器用于地址，32 位用于状态和控制；NO_NEED_DIAG 的状态类项跳过访问。
 */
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

/* DMA 控制器基址：PCI 设备 30、功能 0；该控制器只有一个实例，忽略通道号。 */
static uint64_t dma_base(uint64_t ch)
{
    (void)ch;
    return PCI_ADDR(30, 0);
}

/* DMA 寄存器诊断入口：统一引擎按阶段检查整表，并映射为 DMA 专属错误码。 */
int diag_dma_reg(uint64_t ch, diag_phase_t phase)
{
    uint64_t base = dma_base(ch);
    if (base == 0)
    {
        return ERR_DIAG_RANGE;
    }
    return diag_map_reg_err(peripheral_diag(base, dma_reg, DMA_REG_SIZE, phase), ERR_DMA_REG_INIT_VAL, ERR_DMA_REG_WR);
}

/* ---- 寄存器组描述（供注册表、基准快照、主机模型使用）---- */

const diag_reg_group_t diag_grp_dma = GRP("dma", DMA_CHANNEL_MAX, dma_base, dma_reg, DMA_REG_SIZE);
