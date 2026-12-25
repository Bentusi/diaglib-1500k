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
 *
 *             环回时序（虚拟时间）：
 *               写 DAT -> 记录字节并设定到达时刻 = 当前时间 + 100us；
 *               在到达前读 LSR，DR（数据就绪）为 0，模拟移位器尚未收完；
 *               到达后读 LSR，DR=1，读 DAT 取走字节并清 DR，下一次读 DAT 变回 0。
 *             这样诊断代码必须真的按“轮询 LSR -> 读 DAT -> 超时判断”流程实现，
 *             而不是假设写进去立刻能读到。
 *
 *             故障注入：
 *               - NORX：写 DAT 后不产生 ready，诊断应在超时后报环回失败；
 *               - FRAME：数据仍会回来，但 LSR 始终置帧错误位，诊断必须识别并报线路故障。
 *
 *             注意：模型只模拟内部环回和状态位，不模拟发送/接收 FIFO、中断、
 *             真实波特率时序，也不覆盖 16550 的全部寄存器；未挂模型的寄存器保持普通单元语义。
 **************************************************************************************************/

#include <stddef.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

/*
 * 模型规模：最多 8 个串口通道；一个字节在环回路径上的传输延迟取 100 微秒，
 * 这个值不是芯片真实波特率换算值，而是让诊断的“等待+超时”逻辑有可观察的时间差，
 * 既不会立刻就绪，也不会超过测试里配置的超时上限。每个通道只需保存 DAT/LSR/MCR
 * 三个地址和环回管道状态，其余寄存器（IER/FCR/MCR 等）由普通单元模型处理。
 */
#define SIM_UART_MAX_CH (8u)
#define SIM_UART_LAT_US (100u) /* 一个字节在环回通路上的传输时间（虚拟） */

/*
 * 16550 兼容寄存器位定义：
 *   MCR bit4（Loop）打开内部环回，诊断靠它把发送移位器直接接到接收移位器而不经过外部引脚；
 *   LSR bit0（DR）表示接收缓冲有数据；LSR bit3（FE）表示帧错误；
 *   LSR bit6/7（TEMT/TRDR）表示发送移位器和保持寄存器为空，模型没有发送队列，
 *   所以这两个位恒置 1，保证诊断不会卡在“等发送完成”。
 */
#define SIM_MCR_LOOP (0x10u) /* MCR bit4：手册表 14-8 的回环模式位（LCR bit4 是 eps，不是环回） */
#define SIM_LSR_DR   (0x01u)
#define SIM_LSR_FE   (0x08u)

/*
 * 单通道环回状态：
 *   - dat/lsr/mcr 是寄存器地址，模型通过直通道读 mcr 判断环回是否打开；
 *   - pending 表示有一个字节正在“线路传输”，ready 表示已到达接收缓冲；
 *   - arrive 是到达时刻（虚拟微秒），读 LSR/DAT 时与当前时间比较实现延迟语义。
 * 模型没有真实发送队列，所以一次只缓存一个字节；诊断每次只发一字节并立即回读，
 * 不会同时压入多个字节，单字节缓冲足以覆盖该诊断流程。
 */
typedef struct
{
    uint64_t dat;    /* DAT（THR/RBR 复用）地址 */
    uint64_t lsr;    /* LSR 地址 */
    uint64_t mcr;    /* MCR 地址（环回位在 bit4） */
    uint8_t  byte;   /* 环回管道里的字节 */
    uint8_t  pending;/* 有一个字节正在"传输中" */
    uint8_t  ready;  /* 字节已到达接收侧 */
    uint64_t arrive; /* 到达时刻（虚拟 us） */
} sim_uart_t;

static sim_uart_t g_uart[ SIM_UART_MAX_CH ];

/* 读取 MCR 的 Loop 位（表 14-8），判断当前是否处于内部环回模式。 */
static int sim_uart_loop(const sim_uart_t *u)
{
    return ((diag_sim_cell_read(u->mcr, 1) & SIM_MCR_LOOP) != 0) ? 1 : 0;
}

/*
 * 读 DAT（接收缓冲）：环回模式下若字节已到达且 DR 有效，则返回该字节并清 ready
 * （模拟读 RBR 自动清空接收数据）；尚未到达或未开环回时返回普通寄存器单元中的值。
 * 返回普通值是为了不破坏“未开环回时寄存器可读”的基本语义。
 */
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

/*
 * 写 DAT（发送保持寄存器）：
 *   - 先按普通单元写入，保证寄存器级回读自检能读到最后写入的值；
 *   - 未开环回时到此结束（数据发往外设引脚，模型不模拟外部设备）；
 *   - 开环回时若打开 NORX 故障则不设置 ready，模拟数据丢失；否则记录字节并设置
 *     到达时刻，100us 后读 LSR 才会看到 DR=1。
 */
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

/*
 * 读 LSR（线路状态寄存器）：
 *   - 未开环回时直接返回单元值，不干预寄存器级初值/读写检查；
 *   - 开环回时先置“发送器空”两位（模型无发送队列），再根据字节是否到达设置 DR；
 *   - 若注入 FRAME 故障则强制置帧错误位，证明诊断能识别“有数据但线路出错”。
 * 读 LSR 本身不消耗数据，只有读 DAT 才会清 ready，与硬件读状态/读数据语义一致。
 */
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

/*
 * 按板级配置挂载 UART 行为模型：只处理 uart_comms 清单里出现的通道，
 * 对每个通道查 DAT/LSR/LCR 地址；寄存器表中找不到这套地址就跳过（功能诊断会禁用）。
 * 挂载只改 DAT 的读写回调和 LSR 的读回调；LCR 由诊断/寄存器级逻辑正常写入，
 * 模型读取它判断 LOOP 位，不需要额外挂钩。
 */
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
        u->mcr = diag_reg_addr("uart", ch, "MCR", NULL, NULL);
        if ((u->dat == 0) || (u->lsr == 0) || (u->mcr == 0))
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

/* 清空每个通道的环回管道状态，但保留地址配置由 attach 重新填写。 */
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
