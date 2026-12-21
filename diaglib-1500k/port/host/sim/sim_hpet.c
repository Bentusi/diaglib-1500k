/**************************************************************************************************
 * Filename:   sim_hpet.c
 * Purpose:    HPET 主计数器的行为模型（主机模拟）：按虚拟时基懒计算计数值，
 *             频率取板级配置 diag_hpet_cmp_conf_t.cnt_hz（未填则用芯片层缺省 100MHz）。
 *             这样"HPET 走数 vs 移植层时基"的比对在主机上是可验证的：
 *               SIM_FAULT_HPET_STOP → 计数值冻住，功能诊断必须报"计数器不走"。
 *             模型不接任何写：库对 HPET 全程只读，写进来也不该改变计数，
 *             所以这里只挂读回调（写仍走单元存储，符合"main_counter 可写但被硬件覆盖"的语义）。
 **************************************************************************************************/

#include <stddef.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

#define SIM_HPET_CNT32_MASK (0xFFFFFFFFull)

typedef struct
{
    uint64_t cnt_hz;
    uint64_t frozen; /* 停表后保持的计数值，0 = 未冻结 */
    int      stopped;
} sim_hpet_t;

static sim_hpet_t g_hpet;

static uint64_t sim_hpet_read_counter(uint64_t addr, uint32_t width, void *ctx)
{
    sim_hpet_t *h = (sim_hpet_t *)ctx;
    uint64_t    v;

    (void)addr;
    (void)width;
    if ((diag_sim_faulted() & SIM_FAULT_HPET_STOP) != 0)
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
    diag_sim_attach(mc, sim_hpet_read_counter, NULL, &g_hpet);
}

void sim_hpet_reset(void)
{
    g_hpet.frozen  = 0;
    g_hpet.stopped = 0;
}
