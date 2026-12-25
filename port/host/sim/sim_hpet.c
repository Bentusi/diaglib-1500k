/**************************************************************************************************
 * Filename:   sim_hpet.c
 * Purpose:    HPET 主计数器的行为模型（主机模拟）：按虚拟时基懒计算计数值，
 *             频率取板级配置 diag_hpet_cmp_conf_t.cnt_hz（未填则用芯片层缺省 100MHz）。
 *             这样"HPET 走数 vs 移植层时基"的比对在主机上是可验证的：
 *               SIM_FAULT_HPET_STOP → 计数值冻住，功能诊断必须报"计数器不走"。
 *             模型不接任何写：库对 HPET 全程只读，写进来也不该改变计数，
 *             所以这里只挂读回调（写仍走单元存储，符合"main_counter 可写但被硬件覆盖"的语义）。
 *
 *             实现要点（懒计算）：
 *               不在后台线程里定时递增计数器，而是在每次读 main_counter 时用
 *               “当前虚拟时间（微秒）× 频率 / 1000000”惰性算出 32 位低段计数值。
 *               这样无论诊断何时读、窗口多长，计数差都与虚拟时间严格对应；
 *               同时不需要真实定时器线程，主机测试结果完全确定、可重复。
 *
 *             为什么只模拟 32 位低段：
 *               功能诊断通过两次读取 main_counter 的差值估算频率，只关心窗口内的
 *               增量；返回低 32 位并截断，既能复现计数器回绕前的行为，也避免依赖
 *               两个寄存器读写顺序的复杂时序。
 *
 *             故障注入细节：HPET_STOP 打开后，第一次读到计数器时记录当前计算值并
 *               冻结，之后无论虚拟时间怎么推进都返回同一值；关闭故障后重新按时间计算。
 **************************************************************************************************/

#include <stddef.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

#define SIM_HPET_CNT32_MASK (0xFFFFFFFFull)

/*
 * 模型状态：cnt_hz 是计数频率（HZ，由板级配置给出，缺省 100MHz）；
 * frozen/stopped 用于停表故障——第一次在故障打开时读到计数值就锁存到 frozen，
 * 之后一直返回它，模拟晶振停振或计数器冻结。两字段分开是因为 frozen 可能恰好为 0，
 * 不能拿 0 当“未冻结”的判据。
 */
typedef struct
{
    uint64_t cnt_hz;
    uint64_t frozen; /* 停表后保持的计数值，0 = 未冻结 */
    int      stopped;
} sim_hpet_t;

static sim_hpet_t g_hpet;

/*
 * 读主计数器：正常时按虚拟时间惰性换算成计数值并截断低 32 位；
 * 若 HPET_STOP 故障打开，则第一次读时锁存当前值并保持返回，直到关闭故障。
 * 2026-12 板测语义补齐：general_config bit0 ENABLE_CNF=0 时主计时器停走（手册 §18）。
 * 模拟按该位门控计数——播种默认值 EN=0 时计数器冻结，feat_hpet_cmp 在 BOOT 置起
 * EN=1 后才走数，主机回归因此能端到端验证"引导没开表 → 诊断自愈 → 比对正常"链路。
 * 频率换算用 64 位整数避免溢出，截断前先算出完整值再取低 32 位。
 */
static uint64_t s_sim_gc_addr; /* general_config 地址，0=表里没有（不门控） */

static uint64_t sim_hpet_read_counter(uint64_t addr, uint32_t width, void *ctx)
{
    sim_hpet_t *h = (sim_hpet_t *)ctx;
    uint64_t    v;
    int         enabled;

    (void)addr;
    (void)width;
    enabled = (s_sim_gc_addr == 0) || ((diag_sim_cell_read(s_sim_gc_addr, 8) & 0x1u) != 0);
    if ((enabled == 0) || ((diag_sim_faulted() & SIM_FAULT_HPET_STOP) != 0))
    {
        if (!h->stopped)
        {
            h->stopped = 1;
            h->frozen  = (diag_sim_now() * h->cnt_hz) / 1000000u;
        }
        return h->frozen & SIM_HPET_CNT32_MASK;
    }
    h->stopped = 0;
    v          = (diag_sim_now() * h->cnt_hz) / 1000000u;
    return v & SIM_HPET_CNT32_MASK;
}

/*
 * 按板级配置挂载 HPET 模型：频率优先取 hpet_cmp->cnt_hz，未填或为 0 时用芯片层缺省值；
 * 主计数器寄存器地址从外设表查询，查不到说明该芯片无此寄存器，直接不挂模型。
 * 只挂读回调，写操作保持普通寄存器语义（诊断不写它）。
 */
void sim_hpet_attach(const diag_board_conf_t *board)
{
    uint64_t mc;

    g_hpet.cnt_hz  = DIAG_HPET_CNT_DEF_HZ;
    g_hpet.frozen  = 0;
    g_hpet.stopped = 0;
    if ((board != NULL) && (board->hpet_cmp != NULL) && (board->hpet_cmp->cnt_hz != 0))
    {
        g_hpet.cnt_hz = board->hpet_cmp->cnt_hz;
    }
    mc = diag_reg_addr("hpet", 0, "main_counter", NULL, NULL);
    if (mc == 0)
    {
        return;
    }
    s_sim_gc_addr = diag_reg_addr("hpet", 0, "general_config", NULL, NULL);
    diag_sim_attach(mc, sim_hpet_read_counter, NULL, &g_hpet);
}

/* 清空冻结状态与计数值，保留频率由下一次 attach 重新配置。 */
void sim_hpet_reset(void)
{
    g_hpet.frozen  = 0;
    g_hpet.stopped = 0;
}
