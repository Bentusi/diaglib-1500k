/**************************************************************************************************
 * Filename:   sim_memc.c
 * Purpose:    DDR 控制器 ECC 计数寄存器的行为模型（主机模拟）。
 *             芯片层把这几条寄存器标着 UNCONFIRMED（偏移待手册核对），功能诊断因此默认禁用；
 *             本模型确实仿真了它们，所以挂载时 diag_reg_confirm() 认领，功能项随即生效——
 *             这条路径同时演示了"核对完手册后该怎么让诊断生效"。
 *
 *             SIM_FAULT_ECC_CE → 可纠错错误计数随虚拟时间增长（每 1ms 一次）
 *             SIM_FAULT_ECC_UE → 出现一条不可纠错错误，功能诊断必须立刻报 ERR_DDR_ECC
 *             两者都关闭时计数恒为 0，即"这块内存到目前为止没出过错"。
 **************************************************************************************************/

#include <stddef.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

#define SIM_ECC_CE_PER_MS (1000u) /* 注入时每 1ms 累计一次可纠错错误 */

static uint64_t sim_ecc_read_ce(uint64_t addr, uint32_t width, void *ctx)
{
    (void)addr;
    (void)width;
    (void)ctx;
    if ((diag_sim_faulted() & SIM_FAULT_ECC_CE) == 0)
    {
        return 0;
    }
    return diag_sim_now() / SIM_ECC_CE_PER_MS;
}

static uint64_t sim_ecc_read_ue(uint64_t addr, uint32_t width, void *ctx)
{
    (void)addr;
    (void)width;
    (void)ctx;
    return ((diag_sim_faulted() & SIM_FAULT_ECC_UE) != 0) ? 1u : 0u;
}

static uint64_t sim_ecc_read_addr(uint64_t addr, uint32_t width, void *ctx)
{
    (void)addr;
    (void)width;
    (void)ctx;
    return 0x12345000u; /* 固定"最近出错地址"，只为验证日志通路取到了值 */
}

void sim_memc_attach(const diag_board_conf_t *board)
{
    const reg_t *reg;
    uint64_t     base;

    if ((board == NULL) || (board->ecc == NULL) || (board->ecc->present == 0) || (board->ecc->cnt_base == 0))
    {
        return; /* 板级没确认 ECC 已使能、或没给计数段基址：功能项按缺失处理 */
    }
    base = board->ecc->cnt_base;

    (void)diag_reg_confirm("ddr_ecc", "ecc_err_cnt");
    (void)diag_reg_confirm("ddr_ecc", "ecc_uncorr_cnt");
    (void)diag_reg_confirm("ddr_ecc", "ecc_err_addr");

    reg = diag_reg_lookup("ddr_ecc", "ecc_err_cnt");
    if (reg != NULL)
    {
        diag_sim_attach(base + reg->addr, sim_ecc_read_ce, NULL, NULL);
    }
    reg = diag_reg_lookup("ddr_ecc", "ecc_uncorr_cnt");
    if (reg != NULL)
    {
        diag_sim_attach(base + reg->addr, sim_ecc_read_ue, NULL, NULL);
    }
    reg = diag_reg_lookup("ddr_ecc", "ecc_err_addr");
    if (reg != NULL)
    {
        diag_sim_attach(base + reg->addr, sim_ecc_read_addr, NULL, NULL);
    }
}

void sim_memc_reset(void)
{
    /* 计数由时基与故障位实时算出，无内部状态需要复位 */
}
