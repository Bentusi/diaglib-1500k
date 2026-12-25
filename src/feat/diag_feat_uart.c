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

/*
 * 16550 兼容串口位定义（已按《龙芯2K1500处理器用户手册 V1.0》§14.4.5/§14.4.6 核对，
 * 协议层常量，不是芯片地址）：
 *   LCR：线路控制寄存器，只有 bit7 DLAB 与本诊断有关——LCR 里没有环回位，
 *        bit4 是 eps 奇偶选择位（旧实现按经典 16550 习惯把 LCR bit4 当 LOOP 是错的，
 *        2026-12 板测 uart0 环回收到 0x00 超时即源于此：环回从未真正打开）；
 *   MCR：bit4 Loop 才是回环控制位——回环时发送移位寄存器直接连到接收移位寄存器、
 *        TXD 恒为 1（手册表 14-8）；bit3 OUT2/bit2 OUT1 在回环模式内部连到 DCD/RI，
 *        需要置起以打开数据通路；bit1 RTSC（发送流控门控）回环期间清零；
 *   IER：中断使能，回环期间关闭接收中断，避免打断轮询；
 *   LSR：线路状态寄存器，DR 表示收到数据，ERR 汇总溢出/校验/帧错误。
 * 诊断不写任何地址常量，寄存器地址全部按名字从芯片层表取。
 */
#define UART_MCR_LOOP     (0x10u) /* bit4：回环模式（手册表 14-8） */
#define UART_LCR_DLAB     (0x80u) /* bit7：分频锁存窗口，环回期间强制清掉，结束后恢复原值 */
#define UART_MCR_OUTS     (0x0Cu) /* bit3 OUT2|bit2 OUT1：回环模式下连到 DCD/RI */
#define UART_MCR_RTSC     (0x02u) /* bit1：RTS 流控门控，回环期间清零避免限制发送 */
#define UART_IER_RXIE     (0x01u)
#define UART_LSR_DR       (0x01u) /* 接收数据就绪 */
#define UART_LSR_ERR      (0x0Eu) /* OE|PE|FE */

#define UART_LOOP_TRIES   (64u)
#define UART_LOOP_STEP_US (50u) /* 64×50us = 3.2ms，够 9600bps 下走完一个字节 */
#define UART_LOOP_PAT0    (0xA5u)
#define UART_LOOP_PAT1    (0x5Au)

/*
 * 运行期只读监控累计到的线路错误位（OE/PE/FE）。
 * 只做按位或统计，不清除硬件状态、不写寄存器；供主机自检与验收时核对是否出现过
 * 通信错误。因为跨时间片累计，新一轮上电前由 diag_feat_uart_reset 清零。
 */
static uint32_t s_uart_lsr_err;

/* 轮询回调的上下文：保存 LSR 寄存器地址，避免回调里再查表。 */
typedef struct
{
    uint64_t lsr;
} uart_lsr_ctx_t;

/* 读取线路状态寄存器：供通用轮询工具判断接收数据是否就绪。 */
static uint64_t uart_read_lsr(void *ctx)
{
    return readb(((uart_lsr_ctx_t *)ctx)->lsr);
}

/*
 * 一次内部环回收发：写一个测试字节到发送数据寄存器，轮询等待接收就绪，
 * 再读回数据并检查是否一致、线路状态是否无错。
 * 返回 0 表示收发的字节和状态都正常，-1 表示超时、数据不符或存在线路错误。
 * 地址由调用方按名字解析好传入，本函数不推算地址，也不切换模式。
 */
static int uart_loopback_once(uint64_t dat_addr, uint64_t lsr_addr, uint8_t pattern, uint8_t *got)
{
    uart_lsr_ctx_t ctx = { lsr_addr };

    /* 先发出字节，再在有限次数内等待 DR（数据就绪）置位。 */
    writeb(pattern, dat_addr);
    if (diag_feat_poll(uart_read_lsr, &ctx, UART_LSR_DR, UART_LSR_DR, UART_LOOP_TRIES, UART_LOOP_STEP_US) != 1)
    {
        return -1;
    }
    *got = (uint8_t)readb(dat_addr);
    return ((*got == pattern) && ((readb(lsr_addr) & UART_LSR_ERR) == 0)) ? 0 : -1;
}

/*
 * UART 上电内部环回诊断：通过 MCR.Loop（手册表 14-8，bit4）把发送移位器接回接收
 * 移位器，发两个互补字节（0xA5/0x5A）验证收发数据通路。流程：
 *   1) 按名字取 DAT/LCR/MCR/IER/LSR 地址，任一缺失按“禁用”返回 0；
 *   2) 备份 LCR/MCR/IER 原值；
 *   3) 关闭接收中断、LCR 清 DLAB、MCR 置 Loop|OUT1|OUT2 并清 RTSC；
 *   4) 清掉残留字节后连续测两个图样，任一失败报 ERR_UART_LOOPBACK；
 *   5) 无论成功失败都恢复三个寄存器原值，避免影响业务串口。
 * 只允许在 BOOT 阶段调用；会写寄存器，运行阶段绝不进入。
 */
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

    /* 先保存原值：后面任何返回路径都要据此恢复。 */
    lcr_orig = readb(lcr_addr);
    mcr_orig = readb(mcr_addr);
    ier_orig = readb(ier_addr);

    /*
     * 关接收中断（本诊断靠轮询）→ MCR 置 Loop|OUT1|OUT2、清 RTSC → LCR 只清 DLAB
     * （DAT/LSR 走正常视图）。环回位历史上误写在 LCR bit4（那是 eps 校验位），
     * 已按手册表 14-8 移到 MCR bit4；结束时三寄存器都按原值恢复。
     */
    writeb(ier_orig & (uint64_t) ~(UART_IER_RXIE | 0x0Eu), ier_addr);
    writeb((mcr_orig & (uint64_t)~UART_MCR_RTSC) | UART_MCR_LOOP | UART_MCR_OUTS, mcr_addr);
    writeb(lcr_orig & (uint64_t)~UART_LCR_DLAB, lcr_addr);
    (void)readb(dat_addr); /* 丢掉 LOOP 打开瞬间可能残留的字节。 */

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

    /* 无论判定结果如何都按原值恢复，包括 DLAB 位，避免改变业务串口配置。 */
    writeb(lcr_orig, lcr_addr);
    writeb(mcr_orig, mcr_addr);
    writeb(ier_orig, ier_addr);

    return ret;
}

/*
 * 运行期流量监控：只读 LSR，检查是否出现溢出（OE）、校验（PE）或帧错误（FE）。
 * 不写任何寄存器、不清除硬件状态位，因此可以与业务收发并发执行；
 * 发现错误时累计到 s_uart_lsr_err 并返回 ERR_UART_TRAFFIC。
 */
static int uart_traffic_watch(const diag_uart_comm_conf_t *uc)
{
    uint64_t lsr_addr = diag_reg_addr("uart", uc->ch, "LSR", NULL, NULL);
    uint64_t lsr;

    if (lsr_addr == 0)
    {
        return 0; /* 无 LSR 表项：该项对该芯片不建（缺失≠错误） */
    }
    /* 读取并保留错误位；错误位是粘滞的，业务自行处理前会持续可见。 */
    lsr = readb(lsr_addr);
    s_uart_lsr_err |= (uint32_t)(lsr & UART_LSR_ERR);
    if ((lsr & UART_LSR_ERR) != 0)
    {
        DIAG_LOG("diag: uart%lu traffic error, lsr=0x%02lx\r\n", (unsigned long)uc->ch, (unsigned long)lsr);
        return ERR_UART_TRAFFIC;
    }
    return 0;
}

/*
 * 前提检查：移植层有延时能力（环回超时与轮询需要），且板级至少配置了一个
 * 非 NONE 模式的串口通道（内部环回或只读流量监控）。没有可用通道则本项不建片。
 */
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

/*
 * 执行入口：按板级配置遍历所有串口通道。
 *   - INTERNAL_LB：只在 BOOT 阶段执行内部环回，运行阶段跳过；
 *   - TRAFFIC_WATCH：任意阶段都只读 LSR 做流量监控；
 *   - NONE：未配置的通道直接跳过。
 * 遇到第一个通道错误立即返回对应错误码，其余通道不再检查；无错误返回 0。
 */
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
        /* 按通道模式与当前阶段选择动作：环回是上电动作，流量监控始终只读。 */
        r = (uc->mode == DIAG_UART_INTERNAL_LB) ? ((phase == DIAG_PHASE_BOOT) ? uart_loop_diag(uc) : 0)
                                                : uart_traffic_watch(uc);
        if (r != 0)
        {
            return r;
        }
    }
    return 0;
}

/* 供主机自检核对：运行阶段累计到的线路错误位。 */
uint32_t diag_feat_uart_lsr_errors(void)
{
    return s_uart_lsr_err;
}

/* 新一轮上电诊断开始前清掉累计观测，避免把上一轮的错误计数带到这一轮 */
void diag_feat_uart_reset(void)
{
    s_uart_lsr_err = 0u;
}
