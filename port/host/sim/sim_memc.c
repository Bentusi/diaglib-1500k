/**************************************************************************************************
 * Filename:   sim_memc.c
 * Purpose:    DDR 控制器 ECC 计数寄存器的行为模型（主机模拟）。
 *             芯片层表已按《龙芯2K1500处理器用户手册 V1.0》§12.7 核对建表
 *             （mc_ecc_set 0x0600 / mc_ecc_cnt 0x0610 / mc_ecc_cs_cnt 0x0618），
 *             本模型按同一布局挂回调：CE 与 UE 是同一个 64 位寄存器（0x0610）里的
 *             两个字段（[15:8] / [23:16]），所以只在该地址挂一个组合读回调。
 *
 *             SIM_FAULT_ECC_CE → 可纠错错误计数随虚拟时间增长（每 1ms 一次）
 *             SIM_FAULT_ECC_UE → 出现一条不可纠错错误，功能诊断必须立刻报 ERR_DDR_ECC
 *             两者都关闭时计数恒为 0，即"这块内存到目前为止没出过错"。
 *
 *             字段语义（手册 §12.7）：
 *               - mc_ecc_set[33:32]：ECC 功能使能证据。不挂回调，单元存储初值直接取
 *                 芯片表 defaultv（0x300000000），表示"bootloader 已使能 ECC"这一板级
 *                 前提成立；功能项 diag_feat_ecc 用它做硬件侧证据检查。
 *               - mc_ecc_cnt[15:8]（CE）：故障注入后按虚拟时间每毫秒累加一次；
 *               - mc_ecc_cnt[23:16]（UE）：注入时恒为 1，出现即代表数据不可恢复；
 *               - mc_ecc_cs_cnt（0x0618）：每片 CS 的 CE 累计，模型返回固定示例值，
 *                 仅验证功能诊断能把该值带进日志，不参与判定。
 *
 *             为什么用“按时间现算”而不是内部递增变量：
 *               主机测试可能长时间不读计数器，或者反复读同一个时刻；惰性计算
 *               (now / 1000) 保证同一虚拟时刻读到相同值，两次采样之间有增长才说明
 *               “错误在持续发生”，与真实硬件计数器行为一致且测试可重复。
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

/*
 * 读 mc_ecc_cnt（0x0610）：按手册字段位置组合返回 CE/UE。
 *   [15:8]  CE：未注入故障恒为 0；注入后返回 虚拟时间(us) / 1000；
 *   [23:16] UE：注入 UE 故障时为 1（出现即代表内存数据已不可恢复）。
 */
static uint64_t sim_ecc_read_cnt(uint64_t addr, uint32_t width, void *ctx)
{
    uint64_t faults = diag_sim_faulted();
    uint64_t ce     = ((faults & SIM_FAULT_ECC_CE) != 0u) ? (diag_sim_now() / SIM_ECC_CE_PER_MS) : 0u;
    uint64_t ue     = ((faults & SIM_FAULT_ECC_UE) != 0u) ? 1u : 0u;

    (void)addr;
    (void)width;
    (void)ctx;
    return ((ce & 0xFFu) << 8) | ((ue & 0xFFu) << 16);
}

/* 读 mc_ecc_set（0x0600）：恒返回 [33:32]=0x3，代表"bootloader 训练时已使能 ECC"，
   满足功能项的硬件侧证据检查（板级 ecc->present=1 与该证据同时成立才建片）。 */
static uint64_t sim_ecc_read_set(uint64_t addr, uint32_t width, void *ctx)
{
    (void)addr;
    (void)width;
    (void)ctx;
    return 0x0000000300000000ULL;
}

/* 读 mc_ecc_cs_cnt（0x0618）：固定示例值，仅用于确认诊断读取并把该寄存器带进日志。 */
static uint64_t sim_ecc_read_cs(uint64_t addr, uint32_t width, void *ctx)
{
    (void)addr;
    (void)width;
    (void)ctx;
    return (2u << 8) | 1u; /* CS1 两次、CS0 一次（示例），不参与判定 */
}

/*
 * 按板级配置挂载 DDR ECC 计数模型：
 *   前提是板级显式声明 ecc->present=1，并给出观测段基址（不填 cnt_base 时模型无法
 *   预置，功能项会走芯片层默认基址，主机上没有真实内存控制器，故按缺失处理）。
 *   mc_ecc_ce 与 mc_ecc_ue 同地址（0x0610），只挂一次组合回调；
 *   mc_ecc_cs_cnt 单独挂固定值回调；mc_ecc_set 不挂，直接吃单元存储的表初值。
 * 注意：只需挂读回调，ECC 计数由硬件更新，诊断只读不写。
 */
void sim_memc_attach(const diag_board_conf_t *board)
{
    const reg_t *reg;
    uint64_t     base;
    uint64_t     cnt_addr = 0;

    if ((board == NULL) || (board->ecc == NULL) || (board->ecc->present == 0) || (board->ecc->cnt_base == 0))
    {
        return; /* 板级没确认 ECC 已使能、或没给观测段基址：功能项按缺失处理 */
    }
    base = board->ecc->cnt_base;

    reg = diag_reg_lookup("ddr_ecc", "mc_ecc_set");
    if (reg != NULL)
    {
        diag_sim_attach(base + reg->addr, sim_ecc_read_set, NULL, NULL);
    }
    reg = diag_reg_lookup("ddr_ecc", "mc_ecc_ce");
    if (reg != NULL)
    {
        cnt_addr = base + reg->addr;
        diag_sim_attach(cnt_addr, sim_ecc_read_cnt, NULL, NULL);
    }
    /* mc_ecc_ue 与 mc_ecc_ce 同地址，无需重复挂；仅校验表项确实成对存在。 */
    reg = diag_reg_lookup("ddr_ecc", "mc_ecc_ue");
    if ((reg == NULL) || ((base + reg->addr) != cnt_addr))
    {
        return;
    }
    reg = diag_reg_lookup("ddr_ecc", "mc_ecc_cs_cnt");
    if (reg != NULL)
    {
        diag_sim_attach(base + reg->addr, sim_ecc_read_cs, NULL, NULL);
    }
}

/* 计数完全由虚拟时间与故障位计算，没有内部可变状态需要复位。 */
void sim_memc_reset(void)
{
    /* 计数由时基与故障位实时算出，无内部状态需要复位 */
}
