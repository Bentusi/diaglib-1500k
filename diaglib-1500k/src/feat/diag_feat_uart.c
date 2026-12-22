/**************************************************************************************************
 * Filename:   diag_feat_uart.c
 * Purpose:    UART 应用层功能诊断：BOOT 内部环回（发一个字节收一个字节），
 *             RUN 只读监控业务收发状态位。对应进度报告"UART 通信 70%"里缺的功能部分。
 *
 *             对硬件/系统的设计要求（不满足即 diag_feat_uart_ready() 返回 0，记为缺失）：
 *               1) 环回（DIAG_UART_INTERNAL_LB）要求该口在 BOOT 阶段未被业务持有：
 *                  诊断把 LCR.LOOP 置 1 再按原值恢复，期间该口不得有收发，否则会丢数据。
 *                  被业务占用的串口应填 DIAG_UART_COMM_NONE，或只在 uart_comms 里配流量监控。
 *               2) 流量监控（DIAG_UART_TRAFFIC_WATCH）要求该口在 RUN 阶段由业务正常使用；
 *                  库只读 LSR，不写任何寄存器，OE/PE/FE 任一置位即判失败。
 *               3) 波特率由 bootloader/业务初始化决定，本诊断不重开 DLAB 窗口改分频：
 *                  内部环回在同一波特率下自洽，与波特率数值无关，因此也不需要额外时钟前提。
 *               4) 通道号必须在板级 periphs["uart"].chan_mask 内，否则寄存器级时间片都不建。
 *               5) 环回要有超时判定，移植层须提供 delay_us；缺失时本项按不可执行禁用。
 *
 *             寄存器一律按"组名 + 名字"取自芯片层表（src/periph/diag_uart.c）：
 *             本文件不出现任何地址常量，换芯片只改表。
 * 合同需求:   R8.2 UART 控制器自身状态诊断（RUN 阶段只读 LSR 错误位累计）+ R8.3 应用层通信诊断（BOOT 内部环回）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_io.h"
#include "diaglib/diag_internal.h"
#include "diaglib/errno_diag.h"

/* 16550 兼容位定义：属于协议层常量，与芯片型号无关 */
#define UART_LCR_LOOP     (0x10u) /* bit4：发送移位器输出接回接收输入 */
#define UART_LCR_DLAB     (0x80u) /* bit7：本诊断不碰，只在恢复原值时保持不动 */
#define UART_MCR_AFCE     (0x20u) /* bit5：自动流控，环回期间必须关闭 */
#define UART_MCR_OUTS     (0x03u) /* OUT1|OUT2：环回模式下使能内部数据通路 */
#define UART_IER_RXIE     (0x01u)
#define UART_LSR_DR       (0x01u) /* 接收数据就绪 */
#define UART_LSR_ERR      (0x0Eu) /* OE|PE|FE */

#define UART_LOOP_TRIES   (64u)
#define UART_LOOP_STEP_US (50u) /* 64×50us = 3.2ms，够 9600bps 下走完一个字节 */
#define UART_LOOP_PAT0    (0xA5u)
#define UART_LOOP_PAT1    (0x5Au)

/* RUN 阶段累计的线路错误位（只读监控，跨时间片累加，供验收清单核对趋势） */
static uint32_t s_uart_lsr_err;

typedef struct
{
    uint64_t lsr;
} uart_lsr_ctx_t;

static uint64_t uart_read_lsr(void *ctx)
{
    return readb(((uart_lsr_ctx_t *)ctx)->lsr);
}

/* 一发一收：地址都由调用方按名字从表里取好，本函数不做任何地址推算 */
static int uart_loopback_once(uint64_t dat_addr, uint64_t lsr_addr, uint8_t pattern, uint8_t *got)
{
    uart_lsr_ctx_t ctx = { lsr_addr };

    writeb(pattern, dat_addr);
    if (diag_feat_poll(uart_read_lsr, &ctx, UART_LSR_DR, UART_LSR_DR, UART_LOOP_TRIES, UART_LOOP_STEP_US) != 1)
    {
        return -1;
    }
    *got = (uint8_t)readb(dat_addr);
    return ((*got == pattern) && ((readb(lsr_addr) & UART_LSR_ERR) == 0)) ? 0 : -1;
}

static int uart_loop_diag(const diag_uart_comm_conf_t *uc)
{
    uint64_t lcr_addr, mcr_addr, ier_addr, dat_addr, lsr_addr;
    uint64_t lcr_orig, mcr_orig, ier_orig;
    uint8_t  got = 0;
    int      ret = 0;

    lcr_addr = diag_reg_addr("uart", uc->ch, "LCR", NULL, NULL);
    mcr_addr = diag_reg_addr("uart", uc->ch, "MCR", NULL, NULL);
    ier_addr = diag_reg_addr("uart", uc->ch, "IER", NULL, NULL);
    dat_addr = diag_reg_addr("uart", uc->ch, "DAT", NULL, NULL);
    lsr_addr = diag_reg_addr("uart", uc->ch, "LSR", NULL, NULL);
    if ((lcr_addr | mcr_addr | ier_addr | dat_addr | lsr_addr) == 0)
    {
        DIAG_LOG("diag: uart%lu loopback disabled, chip table lacks DAT/LCR/MCR/IER/LSR\r\n",
                 (unsigned long)uc->ch);
        return 0; /* 表里没有 = 这颗芯片不按本文件的方式提供 UART，禁用而非误判 */
    }

    lcr_orig = readb(lcr_addr);
    mcr_orig = readb(mcr_addr);
    ier_orig = readb(ier_addr);

    /* 关接收中断（本诊断靠轮询）→ 关自动流控并置 OUT1/OUT2 → 打开 LOOP，全程保留 DLAB 原值 */
    writeb(ier_orig & (uint64_t) ~(UART_IER_RXIE | 0x0Eu), ier_addr);
    writeb((mcr_orig & (uint64_t)~UART_MCR_AFCE) | UART_MCR_OUTS, mcr_addr);
    writeb((lcr_orig & (uint64_t)~UART_LCR_DLAB) | UART_LCR_LOOP, lcr_addr);
    (void)readb(dat_addr); /* 丢掉 LOOP 打开瞬间可能残留的字节 */

    if (uart_loopback_once(dat_addr, lsr_addr, UART_LOOP_PAT0, &got) != 0)
    {
        DIAG_LOG("diag: uart%lu loopback mismatch/timeout, got=0x%02x exp=0x%02x\r\n", (unsigned long)uc->ch, got,
                 UART_LOOP_PAT0);
        ret = ERR_UART_LOOPBACK;
    }
    else if (uart_loopback_once(dat_addr, lsr_addr, UART_LOOP_PAT1, &got) != 0)
    {
        DIAG_LOG("diag: uart%lu loopback mismatch/timeout, got=0x%02x exp=0x%02x\r\n", (unsigned long)uc->ch, got,
                 UART_LOOP_PAT1);
        ret = ERR_UART_LOOPBACK;
    }

    /* 无论判定结果如何都按原值恢复，包括 DLAB 位 */
    writeb(lcr_orig, lcr_addr);
    writeb(mcr_orig, mcr_addr);
    writeb(ier_orig, ier_addr);

    return ret;
}

static int uart_traffic_watch(const diag_uart_comm_conf_t *uc)
{
    uint64_t lsr_addr = diag_reg_addr("uart", uc->ch, "LSR", NULL, NULL);
    uint64_t lsr;

    if (lsr_addr == 0)
    {
        return 0; /* 无 LSR 表项：该项对该芯片不建（缺失≠错误） */
    }
    lsr = readb(lsr_addr);
    s_uart_lsr_err |= (uint32_t)(lsr & UART_LSR_ERR);
    if ((lsr & UART_LSR_ERR) != 0)
    {
        DIAG_LOG("diag: uart%lu traffic error, lsr=0x%02lx\r\n", (unsigned long)uc->ch, (unsigned long)lsr);
        return ERR_UART_TRAFFIC;
    }
    return 0;
}

int diag_feat_uart_ready(void)
{
    const diag_board_conf_t *board = diag_board();
    uint32_t                 i;

    if (!diag_feat_can_wait())
    {
        return 0; /* 环回与超时判定都依赖移植层延时 */
    }
    if ((board == NULL) || (board->uart_comms == NULL))
    {
        return 0;
    }
    for (i = 0; i < board->uart_comm_cnt; i++)
    {
        if (board->uart_comms[ i ].mode != DIAG_UART_COMM_NONE)
        {
            return 1;
        }
    }
    return 0;
}

int diag_feat_uart_exec(uint64_t arg, diag_phase_t phase)
{
    const diag_board_conf_t *board = diag_board();
    uint32_t                 i;

    (void)arg;
    if ((board == NULL) || (board->uart_comms == NULL))
    {
        return 0;
    }
    for (i = 0; i < board->uart_comm_cnt; i++)
    {
        const diag_uart_comm_conf_t *uc = &board->uart_comms[ i ];
        int                          r;

        if (uc->mode == DIAG_UART_COMM_NONE)
        {
            continue;
        }
        /* RUN 阶段只做只读的流量监控；环回是上电动作，绝不进运行序列 */
        r = (uc->mode == DIAG_UART_INTERNAL_LB) ? ((phase == DIAG_PHASE_BOOT) ? uart_loop_diag(uc) : 0)
                                                : uart_traffic_watch(uc);
        if (r != 0)
        {
            return r;
        }
    }
    return 0;
}

/* 供主机自检核对：RUN 阶段累计到的线路错误位 */
uint32_t diag_feat_uart_lsr_errors(void)
{
    return s_uart_lsr_err;
}

/* 新一轮上电诊断开始前清掉累计观测，避免把上一轮的错误计数带到这一轮 */
void diag_feat_uart_reset(void)
{
    s_uart_lsr_err = 0u;
}
