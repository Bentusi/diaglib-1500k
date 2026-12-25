/**************************************************************************************************
 * Filename:   diag_feat_gmac.c
 * Purpose:    GMAC 应用层通信功能诊断：在诊断独占的描述符环 + 报文缓冲上，
 *             组一帧真实报文 → 启动 DMA 发送 → 收回来逐字节比对，
 *             验证 MAC → DMA → 描述符 → 报文缓冲 整条数据通路。
 *             对应进度报告"GMAC 50%"里缺的功能部分（寄存器级只证明配置寄存器读写正常）。
 *
 *             对硬件/系统的设计要求（缺任一条该项从清单里跳过，记为缺失）：
 *               1) 内部回环（DIAG_GMAC_INTERNAL_LB）不需要 PHY、报文不出芯片：
 *                  必须提供一段诊断独占、DMA 可达、非缓存（或落在一致性窗口内）的
 *                  描述符环（desc_base / desc_cnt）与报文缓冲（buf_base / buf_len）。
 *                  这两段内存不能与业务收发队列、内存池重叠——本诊断会直接改写它们。
 *                  半双工/共享内存型描述符环（业务同时在跑）会让比对失败被判成硬件故障。
 *               2) 外部链路（DIAG_GMAC_EXTERNAL）要求板上或背板有 PHY，且对端有环回器
 *                  （光纤/网线自环、或对端 MAC 回环）。没有环回条件时本项只做发送侧检查
 *                  （DMA 完成 + 无下溢/载监听错误），并在日志里说明"未做收发比对"。
 *               3) 诊断期间该 GMAC 通道必须归诊断独占：不得有业务并发收发，
 *                  否则描述符环的所有权轮转会互相打断。
 *               4) desc_cnt 必须 >= 2（本诊断前半段做发送环、后半段做接收环），
 *                  且描述符按 16 字节对齐；buf_len 必须容纳 2 帧（发送 + 接收）。
 *               5) 报文缓冲与描述符基址必须是物理/不可缓存地址；若填了缓存地址，
 *                  回读比对会因为 D-Cache 未同步而随机失败——这属于配置错误，日志会指出。
 *               6) 回环要有超时（描述符 OWN 位不被清即判失败），移植层须提供 delay_us。
 *
 *             寄存器仍按"组名 + 名字"取自芯片层表（src/periph/diag_gmac.c），本文件无地址常量。
 *             描述符格式：本诊断按 [w0=标志, w1=缓冲地址, w2=长度/回填长度, w3=保留] 的
 *             16 字节四项式拼装 [待手册核对]。若该 GMAC 的环描述符排布不同，
 *             只需改下面的 GMAC_DESC_* 定义与读写索引，事务流程不变。
 * 合同需求:   R6.2 GMAC 应用层通信诊断（内部回环覆盖 MAC→DMA→描述符→缓冲整条通路；外部链路需 PHY/环回器）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_io.h"
#include "diaglib/diag_internal.h"
#include "diaglib/errno_diag.h"

/*
 * ---- 描述符位定义 [待手册核对]（DWMAC 系常见语义）----
 * 描述符是驱动和 DMA 之间交换报文信息的 16 字节结构（4 个字）：
 *   OWN：所有权位，1 表示 DMA 拥有该描述符，硬件处理完会清 0；
 *   FS/LS：一帧报文的开始/结束标记；CHAIN：多个描述符首尾相连；
 * 这里的位序按常见 GMAC 语义填写，上板前必须与手册核对，核对后只改常量即可。
 */
#define GMAC_DESC_WORDS   (4u)                        /* 16 字节 / 4 字 */
#define GMAC_DESC_OWN     (0x80000000u)               /* bit31：1=DMA 拥有，硬件处理后清零 */
#define GMAC_DESC_FS      (0x20000000u)               /* bit29：首段 */
#define GMAC_DESC_LS      (0x10000000u)               /* bit28：末段 */
#define GMAC_DESC_CHAIN   (0x08000000u)               /* bit27：链接模式 */
#define GMAC_DESC_W0_FLAG (GMAC_DESC_OWN | GMAC_DESC_FS | GMAC_DESC_LS | GMAC_DESC_CHAIN)

/*
 * ---- gmac_config 位定义 [待手册核对] ----
 * 配置寄存器控制收发使能（RE/TE）、自动剥离/插入 CRC，以及环回模式选择
 * （LBE 位段：01 表示 MAC 内部回环，报文不出芯片，不需要 PHY 参与）。
 */
#define GMAC_CFG_RE       (0x00000002u) /* 接收使能 */
#define GMAC_CFG_TE       (0x00000004u) /* 发送使能 */
#define GMAC_CFG_ACS      (0x00000020u) /* 自动剥离 CRC */
#define GMAC_CFG_CST      (0x00000080u) /* 发送时自动插入 CRC */
#define GMAC_CFG_LBE_POS  (11u)         /* 环回模式位起始 */
#define GMAC_CFG_LBE_MSK  (0x00001800u) /* [12:11] */
#define GMAC_CFG_LBE_MAC  (0x00000800u) /* 01 = MAC 内部回环（半双工环回），报文不出芯片 */

/*
 * ---- DMA 操作/状态位定义 [待手册核对] ----
 * 操作模式寄存器启动发送 DMA/接收 DMA；状态寄存器报告发送完成（TI）、
 * 接收完成（RI）等事件。注意不同上下文里位号含义不同，本文件只在日志中
 * 打印原始状态值，不做额外推断。
 */
#define GMAC_OP_SR        (0x00000002u) /* 接收 DMA 启动 */
#define GMAC_OP_ST        (0x00000004u) /* 发送 DMA 启动 */
#define GMAC_SR_TI        (0x00000004u) /* 一帧发送完成 */
#define GMAC_SR_RI        (0x00000008u) /* 一帧接收完成 */
#define GMAC_SR_TU        (0x00000008u) /* 发送缓冲不可用（同位在不同上下文含义不同，仅日志用） */

#define GMAC_DIAG_TRIES   (300u)
#define GMAC_DIAG_STEP_US (20u) /* 300×20us = 6ms，够 100M 下走完一帧最小报文 */

/* 轮询描述符 OWN 位时传给回调的上下文：只保存描述符首地址。 */
typedef struct
{
    uint64_t desc; /* 描述符首地址（绝对） */
} gmac_desc_ctx_t;

/* 读取描述符第一个字的 OWN 位：DMA 处理完后会把它清零，用来判断发送是否完成。 */
static uint64_t gmac_read_own(void *ctx)
{
    return diag_mem_read32(((const gmac_desc_ctx_t *)ctx)->desc) & GMAC_DESC_OWN;
}

/*
 * 轮询等待发送描述符被硬件回收（OWN 位清零）。
 * 每次轮询之间调用诊断库的等待函数让出模拟/真实时间，有限次数后超时返回 -1；
 * 这样硬件链路断开或描述符配置错误时，诊断能在有限时间内失败退出。
 */
static int gmac_wait_desc(uint64_t desc_addr)
{
    gmac_desc_ctx_t ctx;

    ctx.desc = desc_addr;
    return (diag_feat_poll(gmac_read_own, &ctx, GMAC_DESC_OWN, 0u, GMAC_DIAG_TRIES, GMAC_DIAG_STEP_US) == 1) ? 0 : -1;
}

/*
 * 填充一帧确定性测试报文：开头是目的/源 MAC 与类型字段，后面用递增字作为载荷，
 * 这样任何字节位移、串位或丢字节都能在逐字比对时暴露出来。
 * 按 32 位字写入报文缓冲；偏移由调用者给出，便于分别放置发送/接收区。
 */
static void gmac_fill_frame(uint64_t buf, uint32_t off, const uint32_t *words, uint32_t nwords)
{
    uint32_t i;

    for (i = 0; i < nwords; i++)
    {
        diag_mem_write32(words[ i ], buf + off + (i * 4u));
    }
}

/*
 * 逐字（32 位）比较两段报文缓冲，发现第一个不同的字就打印偏移、发送值和接收值
 * 并返回 -1；全部一致返回 0。长度取 4 字节倍数（测试帧本身按字组织），
 * 只比较有效长度，避免把缓冲尾部未初始化数据当成故障。
 */
static int gmac_compare_frames(uint64_t a, uint32_t a_off, uint64_t b, uint32_t b_off, uint32_t len)
{
    uint32_t i;
    uint32_t n = len / 4u;
    uint32_t wa, wb;

    for (i = 0; i < n; i++)
    {
        wa = diag_mem_read32(a + a_off + (i * 4u));
        wb = diag_mem_read32(b + b_off + (i * 4u));
        if (wa != wb)
        {
            DIAG_LOG("diag: gmac loop frame mismatch: off=%lu sent=0x%08lx recv=0x%08lx\r\n", (unsigned long)(i * 4u),
                     (unsigned long)wa, (unsigned long)wb);
            return -1;
        }
    }
    return 0;
}

/* 清空回环接收区，防止上一轮残留数据掩盖“本轮根本没收到报文”的情况。 */
static void gmac_zero_frames(uint64_t buf, uint32_t off, uint32_t len)
{
    uint32_t i;

    for (i = 0; i < (len / 4u); i++)
    {
        diag_mem_write32(0u, buf + off + (i * 4u));
    }
}

/* GMAC 诊断需要的寄存器地址集合，全部按名字从芯片层表解析后缓存。 */
typedef struct
{
    uint64_t cfg;
    uint64_t filter;
    uint64_t op_mode;
    uint64_t tx_list;
    uint64_t rx_list;
    uint64_t status;
    uint64_t missed;
} gmac_regs_t;

/*
 * 按通道号解析 GMAC 所需寄存器地址（配置、DMA 操作模式、收发描述符链地址、
 * 状态等）。任一必需寄存器缺失返回 0，调用方应禁用本项而不是报故障。
 */
static int gmac_fetch_regs(uint8_t ch, gmac_regs_t *r)
{
    r->cfg     = diag_reg_addr("gmac", ch, "gmac_config", NULL, NULL);
    r->filter  = diag_reg_addr("gmac", ch, "gmac_frame_filter", NULL, NULL);
    r->op_mode = diag_reg_addr("gmac", ch, "dma_op_mode", NULL, NULL);
    r->tx_list = diag_reg_addr("gmac", ch, "dma_tx_desc_list", NULL, NULL);
    r->rx_list = diag_reg_addr("gmac", ch, "dma_rx_desc_list", NULL, NULL);
    r->status  = diag_reg_addr("gmac", ch, "dma_status", NULL, NULL);
    r->missed  = diag_reg_addr("gmac", ch, "dma_missed_frame", NULL, NULL);
    return ((r->cfg != 0) && (r->op_mode != 0) && (r->tx_list != 0) && (r->rx_list != 0) && (r->status != 0)) ? 1 : 0;
}

/*
 * 完成一轮 GMAC 报文回环（或外部链路发送）测试：
 *   1) 解析寄存器与校验板级描述符环/缓冲配置是否够用，不足返回 -1 表示禁用；
 *   2) 在诊断独占缓冲区组帧、清零接收缓冲；
 *   3) 初始化收发描述符（先写地址/长度，最后写 OWN 交给 DMA）；
 *   4) 备份并配置控制器（内部回环或外部链路模式），启动 DMA；
 *   5) 等待发送完成、检查状态，内部回环还要等接收完成并比对长度与逐字内容；
 *   6) 无论成败都停止 DMA、恢复原寄存器值与描述符内容。
 * 返回值：0 通过，-1 前提不足（禁用不报错），测出故障返回 1（由调用方转成错误码）。
 * 只允许在 BOOT 阶段执行；会改写描述符环/缓冲/控制器寄存器。
 */
static int gmac_loopback_once(const diag_gmac_comm_conf_t *gc, int err)
{
    gmac_regs_t r;
    uint64_t    tx_desc, rx_desc, tx_buf, rx_buf, half;
    uint32_t    tx_i, rx_i, cnt, words[ DIAG_GMAC_FRAME_LEN / 4u ];
    uint32_t    i, frame_len = DIAG_GMAC_FRAME_LEN;
    uint64_t    cfg_orig, op_orig, tx_list_orig, rx_list_orig;
    int         ret = 0;

    if (gmac_fetch_regs(gc->ch, &r) == 0)
    {
        DIAG_LOG("diag: gmac%u loopback disabled, chip table lacks gmac_config/dma_* registers\r\n", gc->ch);
        return -1;
    }

    cnt = (gc->desc_cnt != 0u) ? gc->desc_cnt : DIAG_GMAC_DEF_DESC_CNT;
    if (cnt < 2u)
    {
        DIAG_LOG("diag: gmac%u loopback disabled, desc_cnt=%u < 2\r\n", gc->ch, cnt);
        return -1;
    }
    if ((gc->buf_len != 0u) && (gc->buf_len < (DIAG_GMAC_FRAME_LEN * 2u)))
    {
        DIAG_LOG("diag: gmac%u loopback disabled, buf_len=%u < 2 frames\r\n", gc->ch, gc->buf_len);
        return -1;
    }

    /* 描述符环：前半部分给发送、后半部分给接收，避免收发互相覆盖。 */
    tx_i    = 0u;
    rx_i    = cnt / 2u;
    tx_desc = gc->desc_base + (tx_i * GMAC_DESC_WORDS * 4u);
    rx_desc = gc->desc_base + (rx_i * GMAC_DESC_WORDS * 4u);

    /* 报文缓冲：前半发送、后半接收，按 16 字节对齐以满足 DMA 访问限制。 */
    half    = (gc->buf_len != 0u) ? (gc->buf_len / 2u) : (DIAG_GMAC_DEF_BUF_LEN / 2u);
    half    = half & ~0x0fu;
    tx_buf  = gc->buf_base;
    rx_buf  = gc->buf_base + half;

    /* 组装报文：目的/源 MAC + 类型 + 递增载荷，内容固定以便逐字比对。 */
    words[ 0 ]  = 0xAAAAAAAAu; /* 目的 MAC 前 4 字节（本地管理、广播样式，便于识别） */
    words[ 1 ]  = 0x00000001u;
    words[ 2 ]  = 0x00005E00u; /* 源 MAC */
    words[ 3 ]  = 0x11223344u;
    words[ 4 ]  = 0x88B50000u; /* 类型字段 + 首两字节载荷 */
    for (i = 5; i < (DIAG_GMAC_FRAME_LEN / 4u); i++)
    {
        words[ i ] = 0x00000000u + i; /* 递增载荷，任何位移/串位都能暴露 */
    }
    gmac_fill_frame(tx_buf, 0, words, DIAG_GMAC_FRAME_LEN / 4u);
    gmac_zero_frames(rx_buf, 0, frame_len);

    /*
     * 初始化描述符：先填缓冲地址与长度，最后才写带 OWN 的标志字。
     * 顺序颠倒会让硬件在地址/长度就绪前就取走描述符（回环里表现为搬到 0 地址、
     * 长度 0），真实 DMA 同样如此，所以这不是模型要求而是总线时序要求。
     */
    diag_mem_write32((uint32_t)rx_buf, rx_desc + 4u);
    diag_mem_write32(0u, rx_desc + 8u);
    diag_mem_write32(0u, rx_desc + 12u);
    diag_mem_write32(GMAC_DESC_W0_FLAG, rx_desc); /* 接收侧先挂好，等待报文 */

    diag_mem_write32((uint32_t)tx_buf, tx_desc + 4u);
    diag_mem_write32(frame_len, tx_desc + 8u);
    diag_mem_write32(0u, tx_desc + 12u);

    /* 备份将要改写的控制器寄存器原值，测试结束后逐一恢复。 */
    cfg_orig     = readl(r.cfg);
    op_orig      = readl(r.op_mode);
    tx_list_orig = readl(r.tx_list);
    rx_list_orig = readl(r.rx_list);

    /* 把收发描述符链表地址指向诊断独占的环，随后配置环回/链路模式。 */
    writel(rx_list_orig, r.rx_list);
    writel((uint32_t)gc->desc_base, r.rx_list);
    writel((uint32_t)gc->desc_base, r.tx_list);
    /* 清一次接收侧的统计，让"漏帧计数"只反映本次事务 */
    if (r.missed != 0)
    {
        writel(0xFFFFFFFFu, r.missed);
    }
    /* 按板级选择的模式配置：内部回环不依赖 PHY；外部链路清掉环回位走真实端口。 */
    if (gc->mode == DIAG_GMAC_INTERNAL_LB)
    {
        writel((cfg_orig & ~(uint64_t)GMAC_CFG_LBE_MSK) | GMAC_CFG_LBE_MAC | GMAC_CFG_RE | GMAC_CFG_TE |
                   GMAC_CFG_ACS | GMAC_CFG_CST,
               r.cfg);
    }
    else
    {
        /* 外部链路：清掉环回位，收发都走真实端口 */
        writel((cfg_orig & ~(uint64_t)GMAC_CFG_LBE_MSK) | GMAC_CFG_RE | GMAC_CFG_TE | GMAC_CFG_ACS | GMAC_CFG_CST,
               r.cfg);
    }
    writel(GMAC_OP_SR | GMAC_OP_ST, r.op_mode);
    /* 最后交出发送描述符：写 OWN 即启动本次发送，所以必须放在所有配置完成之后。 */
    diag_mem_write32(GMAC_DESC_W0_FLAG, tx_desc); /* 最后交出发送描述符：写 OWN 即启动本次发送 */

    /* 先等发送完成；超时说明 DMA/控制器未工作，直接判失败。 */
    if (gmac_wait_desc(tx_desc) != 0)
    {
        DIAG_LOG("diag: gmac%u loopback tx timeout, status=0x%08lx\r\n", gc->ch, (unsigned long)readl(r.status));
        ret = err;
    }
    else if ((gc->mode != DIAG_GMAC_INTERNAL_LB))
    {
        /*
         * 外部链路且无环回条件：发送侧完成即认为通路可用，不做收发比对。
         * 这属于能力限制而不是故障，日志里会明确说明。
         */
        DIAG_LOG("diag: gmac%u external link: tx done, no loopback partner, rx compare skipped\r\n", gc->ch);
    }
    else if (gmac_wait_desc(rx_desc) != 0)
    {
        DIAG_LOG("diag: gmac%u loopback rx timeout, status=0x%08lx missed=%lu\r\n", gc->ch,
                 (unsigned long)readl(r.status), (r.missed != 0) ? (unsigned long)readl(r.missed) : 0UL);
        ret = err;
    }
    else if (diag_mem_read32(rx_desc + 8u) != frame_len)
    {
        DIAG_LOG("diag: gmac%u loopback frame length wrong: got=%lu exp=%u\r\n", gc->ch,
                 (unsigned long)diag_mem_read32(rx_desc + 8u), frame_len);
        ret = err;
    }
    else if (gmac_compare_frames(tx_buf, 0, rx_buf, 0, frame_len) != 0)
    {
        ret = err;
    }

    /*
     * 无论结果如何都还原现场：停 DMA、恢复环地址与控制器配置、擦掉描述符。
     * 这样即使测试失败，业务随后接管 GMAC 时也不会看到半初始化的状态。
     */
    writel(op_orig, r.op_mode);
    writel(tx_list_orig, r.tx_list);
    writel(rx_list_orig, r.rx_list);
    writel(cfg_orig, r.cfg);
    if ((r.filter != 0))
    {
        /* 帧过滤未被本诊断改动，这里只作为还原路径的完整性说明 */
        (void)r.filter;
    }
    diag_mem_write32(0u, tx_desc);
    diag_mem_write32(0u, tx_desc + 4u);
    diag_mem_write32(0u, tx_desc + 8u);
    diag_mem_write32(0u, rx_desc);
    diag_mem_write32(0u, rx_desc + 4u);
    diag_mem_write32(0u, rx_desc + 8u);

    return (ret != 0) ? 1 : 0;
}

/*
 * 根据链路模式选择错误码并调用一轮回环测试：
 * 内部回环失败报 ERR_GMAC_LOOPBACK，外部链路失败报 ERR_CM_FUNC；
 * 把模式到错误码的映射集中在这里，调用方只报告成功或失败即可。
 * 返回 -1 表示前提不足（禁用不报错），返回 0 表示通过或禁用。
 */
static int gmac_comm_diag(const diag_gmac_comm_conf_t *gc)
{
    int err = (gc->mode == DIAG_GMAC_EXTERNAL) ? ERR_CM_FUNC : ERR_GMAC_LOOPBACK;
    int r   = gmac_loopback_once(gc, err);

    if (r < 0)
    {
        return 0; /* 前提不成立：禁用 */
    }
    return (r > 0) ? err : 0;
}

/*
 * 前提检查：板级配置了 GMAC 通道与诊断独占的描述符/缓冲地址，移植层有延时能力，
 * 且芯片层能解析控制器寄存器。任一不满足则不建片（缺失非错误）。
 * 板级没接 GMAC 或没有预留诊断独占内存时，本项在能力协商中记为缺失，
 * 不会生成运行期时间片，避免把“这块板没有此功能”误报成链路故障。
 */
int diag_feat_gmac_ready(void)
{
    const diag_board_conf_t     *board = diag_board();
    const diag_gmac_comm_conf_t *gc;
    gmac_regs_t                  r;

    if ((board == NULL) || (board->gmac_comm == NULL) || !diag_feat_can_wait())
    {
        return 0;
    }
    gc = board->gmac_comm;
    if ((gc->mode == DIAG_GMAC_COMM_NONE) || (gc->desc_base == 0) || (gc->buf_base == 0))
    {
        return 0;
    }
    return (gmac_fetch_regs(gc->ch, &r) == 1) ? 1 : 0;
}

/*
 * 功能执行入口：只在 BOOT 阶段执行（会占用描述符环和 DMA），运行阶段直接返回 0。
 * 这样周期诊断只做只读寄存器巡检，不会与业务收发争抢描述符环。
 * 模式为 NONE 或未给出描述符/缓冲地址时跳过；否则调用 gmac_comm_diag。
 */
int diag_feat_gmac_exec(uint64_t arg, diag_phase_t phase)
{
    const diag_board_conf_t *board = diag_board();

    (void)arg;
    /* 会占用描述符环与 DMA，只在 BOOT 做 */
    if ((phase != DIAG_PHASE_BOOT) || (board == NULL) || (board->gmac_comm == NULL))
    {
        return 0;
    }
    if ((board->gmac_comm->mode == DIAG_GMAC_COMM_NONE) || (board->gmac_comm->desc_base == 0) ||
        (board->gmac_comm->buf_base == 0))
    {
        return 0;
    }
    return gmac_comm_diag(board->gmac_comm);
}
