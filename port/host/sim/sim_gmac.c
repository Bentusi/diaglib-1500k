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
 *
 *             描述符布局（与芯片外设表和功能诊断保持一致）：
 *               每个描述符 16 字节，前 3 个 32 位字分别是：
 *                 W0：控制/状态字，最高位 OWN（bit31）=1 表示“归硬件所有”；
 *                 W1：数据缓冲区地址（本模型只处理 32 位地址）；
 *                 W2：本帧长度（发送描述符由软件填写，接收描述符由硬件回填）。
 *               描述符环前一半给发送、后一半给接收，诊断在发送描述符写 OWN 发起传输，
 *               在接收描述符写 OWN 表示接收缓冲已准备好。
 *
 *             传输流程（模拟 DMA 搬运）：
 *               1) 诊断向接收描述符写 OWN=1（调用 rx_arm，模型记 armed=1）；
 *               2) 诊断填好发送缓冲和发送描述符，再写发送描述符 OWN=1（调用 tx_done）；
 *               3) 模型读取发送描述符的缓冲地址与长度，把数据按 32 位字搬到接收缓冲；
 *               4) 回填接收描述符长度、清除收发两侧 OWN 位，并在 dma_status 置 TI|RI；
 *               5) 诊断看到 OWN 清零后比对发送缓冲区与接收缓冲区内容，一致则通过。
 *
 *             为什么必须做真实搬运而不是“直接返回成功”：
 *               只有真的按描述符地址/长度搬运，描述符基址填错、长度字段回填错误、
 *               收发缓冲重叠等问题才会表现为比对失败；否则诊断逻辑里的地址计算错误
 *               会被“永远一致”的假模型掩盖。
 *
 *             故障注入与限制：
 *               - DROP：写发送 OWN 后不回收描述符，诊断轮询有限次数后超时报失败；
 *               - CORRUPT：搬运后在帧中间某个字异或 0xDEADBEEF，诊断比对报内容不一致；
 *               - 模型只支持单通道、单描述符收发各一帧、32 位地址，且不做真实以太网
 *                 MAC/PHY 时序；这些简化不影响功能诊断路径的验证。
 **************************************************************************************************/

#include <stddef.h>
#include <string.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

/*
 * 描述符字段定义：
 *   OWN 是所有权位，1 表示描述符归硬件（DMA）所有，软件写 1 发起动作，硬件完成后清 0；
 *   W0/W1/W2 是以字节为单位的描述符内偏移：控制字、缓冲地址、帧长度。
 * 这些偏移来自本项目的简化描述符格式，与真实网卡描述符可能不同，但收发两侧约定一致。
 */
#define SIM_DESC_OWN (0x80000000u)
#define SIM_DESC_W0  (0u)
#define SIM_DESC_W1  (4u) /* 缓冲地址 */
#define SIM_DESC_W2  (8u) /* 长度 */

/*
 * GMAC 模型状态：
 *   - tx_desc/rx_desc 分别是发送和接收描述符的起始地址（由板级配置的 desc_base 与
 *     描述符数量各分一半算出）；
 *   - status 是 dma_status 寄存器地址，用于回填发送/接收完成标志；
 *   - armed 表示接收描述符已经由软件交给硬件，只有 armed=1 时发送完成才做回环搬运。
 * 全局只有一个实例，因为板级配置只描述一个 GMAC 通信通道。
 */
typedef struct
{
    uint64_t tx_desc;
    uint64_t rx_desc;
    uint64_t status; /* dma_status 寄存器地址 */
    uint8_t  armed;  /* 接收描述符已就绪 */
} sim_gmac_t;

static sim_gmac_t g_gmac;

/*
 * 按 32 位字复制内存：从 src 搬 len/4 个字到 dst。
 * 诊断侧也是按字填帧与比对，模型保持同一粒度，避免字节序/非对齐差异；
 * len 向下取整到 4 字节，非 4 的倍数部分不搬运，与简化描述符协议一致。
 */
static void sim_gmac_copy(uint64_t dst, uint64_t src, uint32_t len)
{
    uint32_t i;

    for (i = 0; i < (len / 4u); i++)
    {
        diag_sim_cell_write_raw(dst + (i * 4u), 4, diag_sim_cell_read(src + (i * 4u), 4));
    }
}

/*
 * 处理对发送描述符控制字（W0）的写：
 *   1) 先把写入值保存到描述符；
 *   2) 若 OWN 位为 0，说明只是普通清理操作，不需要发起传输；
 *   3) DROP 故障打开时不回收描述符（OWN 保持 1），诊断会因等待超时报错；
 *   4) 若接收侧未 arm（armed=0），只回收发送描述符，不搬运数据；
 *   5) 否则读取发送缓冲地址与长度，搬运到接收缓冲；CORRUPT 故障时改写中间一个字；
 *   6) 回填接收描述符长度、清收发 OWN，并在 dma_status 置发送/接收完成位（TI|RI）。
 */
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

/* 处理对接收描述符控制字（W0）的写：保存写入值，OWN=1 表示接收缓冲已就绪。 */
static void sim_gmac_rx_arm(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_gmac_t *g = (sim_gmac_t *)ctx;

    (void)addr;
    (void)width;
    diag_sim_cell_write_raw(g->rx_desc, 4, val);
    g->armed = ((val & SIM_DESC_OWN) != 0) ? 1 : 0;
}

/*
 * 按板级配置挂载 GMAC 模型：
 *   - 前提：gmac_comm 非空、模式不是禁用、描述符基址与缓冲基址都非 0，描述符数≥2；
 *   - 发送描述符从 desc_base 开始，接收描述符从“前半段”之后开始；
 *     每个描述符 16 字节，描述符总数由板级配置给出或取默认值；
 *   - 描述符环和报文缓冲是普通内存，不是寄存器，必须显式声明为 RAM 区间，
 *     否则模型写这些地址会被当作只读寄存器而丢弃；
 *   - 给发送描述符起始地址挂写回调（触发传输完成），给接收描述符起始地址挂
 *     写回调（标记接收就绪），其余字节走普通 RAM 读写。
 */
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

/* 清空收发状态（未 arm、描述符地址清 0），供每次测试重新挂载前调用。 */
void sim_gmac_reset(void)
{
    memset(&g_gmac, 0, sizeof(g_gmac));
}
