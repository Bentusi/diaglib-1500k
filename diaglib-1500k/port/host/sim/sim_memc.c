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
 *
 *             三个计数寄存器的语义：
 *               - ecc_err_cnt：可纠正错误（CE）累计次数，正常应为 0；故障注入后按
 *                 虚拟时间每毫秒累加一次，诊断在两轮采样间看到增长即判定异常；
 *               - ecc_uncorr_cnt：不可纠正错误（UE）累计次数，出现一次就代表数据已损坏，
 *                 功能诊断看到非 0 必须立即报 ERR_DDR_ECC；
 *               - ecc_err_addr：最近一次错误地址，模型固定返回一个常数，只用于验证
 *                 诊断能把地址带进日志，不参与通过/失败判定。
 *
 *             为什么用“按时间现算”而不是内部递增变量：
 *               主机测试可能长时间不读计数器，或者反复读同一个时刻；惰性计算
 *               (now / 1000) 保证同一虚拟时刻读到相同值，两次采样之间有增长才说明
 *               “错误在持续发生”，与真实硬件计数器行为一致且测试可重复。
 *
 *             确认机制（UNCONFIRMED 寄存器）：
 *               芯片寄存器表把这几项标成待手册确认，因此默认不参与诊断。本模型确实
 *               按上述语义仿真了它们，所以 attach 时调用 diag_reg_confirm() 认领，
 *               让功能项在主机上生效；真实板卡必须先核对寄存器偏移再同样认领。
 **************************************************************************************************/

#include <stddef.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

/*
 * 故障注入时，可纠错错误累计速度：每 1000 微秒（1 毫秒）增加 1 次。
 * 取 1ms 是为了让诊断在 10ms 采样窗口内稳定看到明显增长，又不至于无限增长溢出。
 */
#define SIM_ECC_CE_PER_MS (1000u) /* 注入时每 1ms 累计一次可纠错错误 */

/* 读可纠错错误计数：未注入故障恒为 0；注入后返回 虚拟时间(us) / 1000。 */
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

/* 读不可纠错错误计数：注入 UE 故障时恒返回 1（出现即代表内存数据已不可恢复）。 */
static uint64_t sim_ecc_read_ue(uint64_t addr, uint32_t width, void *ctx)
{
    (void)addr;
    (void)width;
    (void)ctx;
    return ((diag_sim_faulted() & SIM_FAULT_ECC_UE) != 0) ? 1u : 0u;
}

/* 读最近出错地址：固定返回一个示例地址，仅用于确认诊断读取并记录了该寄存器的值。 */
static uint64_t sim_ecc_read_addr(uint64_t addr, uint32_t width, void *ctx)
{
    (void)addr;
    (void)width;
    (void)ctx;
    return 0x12345000u; /* 固定"最近出错地址"，只为验证日志通路取到了值 */
}

/*
 * 按板级配置挂载 DDR ECC 计数模型：
 *   前提是板级显式声明 ecc->present=1 且给出计数段基址（芯片层这些寄存器尚未确认，
 *   不能从默认地址猜）。满足前提后先向寄存器表“认领”这三项 UNCONFIRMED 寄存器，
 *   再按“基址 + 表内偏移”挂读回调。任一项在表里找不到就跳过，不会阻塞其他项。
 * 注意：只需挂读回调，ECC 计数由硬件更新，诊断只读不写。
 */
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

/* 计数完全由虚拟时间与故障位计算，没有内部可变状态需要复位。 */
void sim_memc_reset(void)
{
    /* 计数由时基与故障位实时算出，无内部状态需要复位 */
}
