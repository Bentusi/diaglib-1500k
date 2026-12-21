/**************************************************************************************************
 * Filename:   sim_gmac.c
 * Purpose:    GMAC 内部回环 + DMA 描述符环的行为模型（主机模拟）。
 *             诊断把一帧报文填进发送缓冲、置描述符 OWN 位后，本模型按 DWMAC 式的所有权轮转
 *             真的把报文从发送缓冲搬到接收缓冲、回填长度、清 OWN 并置 DMA 状态位。
 *             这样功能诊断里的"逐字比对收发内容"才有意义：
 *               描述符基址写错 → 搬到别处 → 比对失败
 *               长度域没回填 → 长度判定失败
 *               缓冲重叠 → 后写覆盖前写 → 比对失败
 *             而不是模型直接返回"永远一致"。
 *
 *             SIM_FAULT_GMAC_DROP    → 发送描述符不被回收（DMA 不动），诊断须报发送超时
 *             SIM_FAULT_GMAC_CORRUPT → 帧搬过去了但中间一个字被改写，诊断须报内容不一致
 **************************************************************************************************/

#include <stddef.h>
#include <string.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

#define SIM_DESC_OWN (0x80000000u)
#define SIM_DESC_W0  (0u)
#define SIM_DESC_W1  (4u) /* 缓冲地址 */
#define SIM_DESC_W2  (8u) /* 长度 */

typedef struct
{
    uint64_t tx_desc;
    uint64_t rx_desc;
    uint64_t status; /* dma_status 寄存器地址 */
    uint8_t  armed;  /* 接收描述符已就绪 */
} sim_gmac_t;

static sim_gmac_t g_gmac;

/* 按字搬运：诊断侧也是按字填帧与比对，模型保持同一粒度 */
static void sim_gmac_copy(uint64_t dst, uint64_t src, uint32_t len)
{
    uint32_t i;

    for (i = 0; i < (len / 4u); i++)
    {
        diag_sim_cell_write_raw(dst + (i * 4u), 4, diag_sim_cell_read(src + (i * 4u), 4));
    }
}

static void sim_gmac_tx_done(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_gmac_t *g = (sim_gmac_t *)ctx;
    uint64_t    tx_buf, rx_buf, len, rx_flags;

    (void)addr;
    (void)width;
    diag_sim_cell_write_raw(g->tx_desc, 4, val);
    if ((val & SIM_DESC_OWN) == 0)
    {
        return; /* 不是"交还给硬件"的写，无需处理 */
    }
    if ((diag_sim_faulted() & SIM_FAULT_GMAC_DROP) != 0)
    {
        return; /* DMA 不动：OWN 保持置位，诊断侧超时即判故障 */
    }

    tx_buf = diag_sim_cell_read(g->tx_desc + SIM_DESC_W1, 4);
    len    = diag_sim_cell_read(g->tx_desc + SIM_DESC_W2, 4);
    if (!g->armed)
    {
        /* 发送完成但接收侧没准备好描述符：只回收发送描述符 */
        diag_sim_cell_write_raw(g->tx_desc, 4, val & (uint64_t)~SIM_DESC_OWN);
        return;
    }
    rx_buf   = diag_sim_cell_read(g->rx_desc + SIM_DESC_W1, 4);
    rx_flags = diag_sim_cell_read(g->rx_desc + SIM_DESC_W0, 4);

    sim_gmac_copy(rx_buf, tx_buf, (uint32_t)len);
    if ((diag_sim_faulted() & SIM_FAULT_GMAC_CORRUPT) != 0)
    {
        uint32_t mid = (uint32_t)((len / 8u) & ~3u); /* 帧中间某个字被改写 */

        diag_sim_cell_write_raw(rx_buf + mid, 4, diag_sim_cell_read(rx_buf + mid, 4) ^ 0xDEADBEEFu);
    }
    /* 接收描述符：回填长度、清 OWN 交还软件 */
    diag_sim_cell_write_raw(g->rx_desc + SIM_DESC_W2, 4, len);
    diag_sim_cell_write_raw(g->rx_desc + SIM_DESC_W0, 4, rx_flags & (uint64_t)~SIM_DESC_OWN);
    diag_sim_cell_write_raw(g->tx_desc, 4, val & (uint64_t)~SIM_DESC_OWN);
    if (g->status != 0)
    {
        diag_sim_cell_write_raw(g->status, 4, diag_sim_cell_read(g->status, 4) | 0x0Cu); /* TI|RI */
    }
    g->armed = 0;
}

static void sim_gmac_rx_arm(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_gmac_t *g = (sim_gmac_t *)ctx;

    (void)addr;
    (void)width;
    diag_sim_cell_write_raw(g->rx_desc, 4, val);
    g->armed = ((val & SIM_DESC_OWN) != 0) ? 1 : 0;
}

void sim_gmac_attach(const diag_board_conf_t *board)
{
    const diag_gmac_comm_conf_t *gc;
    uint32_t                     cnt, buf_len;

    if ((board == NULL) || (board->gmac_comm == NULL))
    {
        return;
    }
    gc = board->gmac_comm;
    if ((gc->mode == DIAG_GMAC_COMM_NONE) || (gc->desc_base == 0) || (gc->buf_base == 0))
    {
        return;
    }
    cnt     = (gc->desc_cnt != 0u) ? gc->desc_cnt : DIAG_GMAC_DEF_DESC_CNT;
    buf_len = (gc->buf_len != 0u) ? gc->buf_len : DIAG_GMAC_DEF_BUF_LEN;
    if (cnt < 2u)
    {
        return;
    }

    memset(&g_gmac, 0, sizeof(g_gmac));
    g_gmac.tx_desc = gc->desc_base;
    g_gmac.rx_desc = gc->desc_base + ((cnt / 2u) * 16u);
    g_gmac.status  = diag_reg_addr("gmac", gc->ch, "dma_status", NULL, NULL);

    /* 描述符环与报文缓冲是 RAM，不是寄存器：显式声明为可读写区间 */
    diag_sim_ram(gc->desc_base, cnt * 16u);
    diag_sim_ram(gc->buf_base, buf_len);

    diag_sim_attach(g_gmac.tx_desc, NULL, sim_gmac_tx_done, &g_gmac);
    diag_sim_attach(g_gmac.rx_desc, NULL, sim_gmac_rx_arm, &g_gmac);
}

void sim_gmac_reset(void)
{
    memset(&g_gmac, 0, sizeof(g_gmac));
}
