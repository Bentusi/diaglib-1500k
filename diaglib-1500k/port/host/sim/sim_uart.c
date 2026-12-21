/**************************************************************************************************
 * Filename:   sim_uart.c
 * Purpose:    16550 UART 的内部环回行为模型（主机模拟）。
 *             让"写发送保持寄存器 → 数据经过发送移位器 → 回到接收缓冲 → LSR.DR 置位"
 *             这条通路按虚拟时间真实走一遍，而不是把 LSR 直接读成"永远就绪"。
 *             这样功能诊断的轮询与超时代码才真的被测到：
 *               SIM_FAULT_UART_NORX  → 数据发出去不回来，诊断必须报环回超时
 *               SIM_FAULT_UART_FRAME → 数据回来了但带帧错误位，诊断必须判失败
 *
 *             模型只在 LCR.LOOP=1（诊断打开内部环回）时接管 DAT/LSR 的动态语义；
 *             LOOP=0 时按普通寄存器语义转发到单元存储，不影响寄存器级诊断的初值/写回比对。
 **************************************************************************************************/

#include <stddef.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

#define SIM_UART_MAX_CH (8u)
#define SIM_UART_LAT_US (100u) /* 一个字节在环回通路上的传输时间（虚拟） */

#define SIM_LCR_LOOP (0x10u)
#define SIM_LSR_DR   (0x01u)
#define SIM_LSR_FE   (0x08u)

typedef struct
{
    uint64_t dat;    /* DAT（THR/RBR 复用）地址 */
    uint64_t lsr;    /* LSR 地址 */
    uint64_t lcr;    /* LCR 地址 */
    uint8_t  byte;   /* 环回管道里的字节 */
    uint8_t  pending;/* 有一个字节正在"传输中" */
    uint8_t  ready;  /* 字节已到达接收侧 */
    uint64_t arrive; /* 到达时刻（虚拟 us） */
} sim_uart_t;

static sim_uart_t g_uart[ SIM_UART_MAX_CH ];

static int sim_uart_loop(const sim_uart_t *u)
{
    return ((diag_sim_cell_read(u->lcr, 1) & SIM_LCR_LOOP) != 0) ? 1 : 0;
}

static uint64_t sim_uart_read_dat(uint64_t addr, uint32_t width, void *ctx)
{
    sim_uart_t *u = (sim_uart_t *)ctx;

    (void)addr;
    (void)width;
    if (!sim_uart_loop(u))
    {
        return diag_sim_cell_read(u->dat, 1);
    }
    if (u->ready && (diag_sim_now() >= u->arrive))
    {
        u->ready = 0; /* 取走即空，DR 随之落下 */
        return u->byte;
    }
    return diag_sim_cell_read(u->dat, 1);
}

static void sim_uart_write_dat(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_uart_t *u = (sim_uart_t *)ctx;

    (void)addr;
    (void)width;
    /* 先按普通寄存器语义落一份，保证寄存器级读回比对不受影响 */
    diag_sim_cell_write_raw(u->dat, 1, val);
    if (!sim_uart_loop(u))
    {
        return; /* 环回没开：写 THR 只是发出去，模型不关心去向 */
    }
    if ((diag_sim_faulted() & SIM_FAULT_UART_NORX) != 0)
    {
        u->pending = 0; /* 数据在线路上丢了：永远不会有 ready */
        return;
    }
    u->byte    = (uint8_t)val;
    u->pending = 1;
    u->ready   = 1;
    u->arrive  = diag_sim_now() + SIM_UART_LAT_US;
}

static uint64_t sim_uart_read_lsr(uint64_t addr, uint32_t width, void *ctx)
{
    sim_uart_t *u    = (sim_uart_t *)ctx;
    uint64_t    v    = diag_sim_cell_read(u->lsr, 1);

    (void)addr;
    (void)width;
    if (!sim_uart_loop(u))
    {
        return v;
    }
    v |= 0xC0u; /* TEMT|TRDR：发送侧总是空的（模型没有真实移位队列） */
    if (u->ready && (diag_sim_now() >= u->arrive))
    {
        v |= SIM_LSR_DR;
    }
    else
    {
        v &= (uint64_t)~SIM_LSR_DR;
    }
    if ((diag_sim_faulted() & SIM_FAULT_UART_FRAME) != 0)
    {
        v |= SIM_LSR_FE; /* 环回通了但线路有帧错：功能诊断须判失败 */
    }
    return v;
}

void sim_uart_attach(const diag_board_conf_t *board)
{
    uint32_t i;

    if ((board == NULL) || (board->uart_comms == NULL))
    {
        return;
    }
    for (i = 0; i < board->uart_comm_cnt; i++)
    {
        uint8_t ch = board->uart_comms[ i ].ch;
        sim_uart_t *u;

        if (ch >= SIM_UART_MAX_CH)
        {
            continue;
        }
        u = &g_uart[ ch ];
        u->dat = diag_reg_addr("uart", ch, "DAT", NULL, NULL);
        u->lsr = diag_reg_addr("uart", ch, "LSR", NULL, NULL);
        u->lcr = diag_reg_addr("uart", ch, "LCR", NULL, NULL);
        if ((u->dat == 0) || (u->lsr == 0) || (u->lcr == 0))
        {
            continue; /* 表里没有这套寄存器：不仿真，功能诊断会自行禁用 */
        }
        u->byte    = 0;
        u->pending = 0;
        u->ready   = 0;
        u->arrive  = 0;
        diag_sim_attach(u->dat, sim_uart_read_dat, sim_uart_write_dat, u);
        diag_sim_attach(u->lsr, sim_uart_read_lsr, NULL, u);
    }
}

void sim_uart_reset(void)
{
    uint32_t i;

    for (i = 0; i < SIM_UART_MAX_CH; i++)
    {
        g_uart[ i ].byte    = 0;
        g_uart[ i ].pending = 0;
        g_uart[ i ].ready   = 0;
        g_uart[ i ].arrive  = 0;
    }
}
