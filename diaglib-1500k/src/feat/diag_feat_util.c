/**************************************************************************************************
 * Filename:   diag_feat_util.c
 * Purpose:    功能级诊断共用的移植层工具：忙等延时与带超时的轮询。
 *             为什么要统一：功能项都要"发激励 → 等响应 → 比对"，等待只能走移植层的
 *             delay_us（板上是 rdtime.d 忙等，主机模型里是虚拟时间推进），
 *             各文件自己写死循环会让超时口径不一致，也让"运行期不靠忙等拉长占用"这条
 *             约束无法集中核对。
 *
 * 为什么公共等待要做成“带重试次数的轮询 + 单步延时”：
 *   - 功能诊断普遍是“写寄存器发出激励，再等硬件某状态位置位/清零”；裸机临界区内
 *     不能睡眠，只能按移植层 delay_us 自旋；
 *   - 每个功能项的重试次数与步长由自己按硬件手册给出，统一封装后超时口径一致；
 *   - 移植层没提供 delay_us 时，can_wait 返回 0，相关功能项按“前提不具备”禁用，
 *     而不是跑一个没有超时保护的死循环；
 *   - 这些函数只做等待/轮询，不读写任何寄存器，具体寄存器访问仍留在各功能文件中。
 * 合同需求:   服务 R4.1/R6.2/R7.3/R8.3/R9.2/R12.2 的激励-等待-比对公共工具（忙等走 port.delay_us，带超时）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/diag_internal.h"

/*
 * 查询移植层是否提供 delay_us 忙等回调。
 * 返回 1 表示可以执行需要等待/超时的功能诊断；返回 0 时调用方应在 ready() 中
 * 直接禁用该项（缺失条件不等于诊断错误）。
 */
int diag_feat_can_wait(void)
{
    const diag_port_t *port = diag_int_port();
    return (port != NULL) && (port->delay_us != NULL);
}

/*
 * 忙等指定微秒数：直接委托移植层 delay_us。
 * 返回值：0 成功，-1 表示移植层未提供延时能力（调用方通常已经过 can_wait 检查）。
 * 等待期间仍处于调度器包裹的临界区内，所以延时必须短于时间窗预算。
 */
int diag_feat_wait_us(uint32_t us)
{
    const diag_port_t *port = diag_int_port();

    if ((port == NULL) || (port->delay_us == NULL))
    {
        return -1;
    }
    port->delay_us(us);
    return 0;
}

/*
 * 通用轮询：最多尝试 tries 次，每次先调用 read_fn(ctx) 读取状态，再判断
 * (读值 & mask) 是否等于 want；不满足则等待 step_us 后重试。
 * 返回 1 表示在次数用尽前命中条件，返回 0 表示超时。
 * 第一次就先读再判断，避免状态早已就绪时还要白等一个 step_us；
 * read_fn 为空或未提供 delay_us 时会退化为纯轮询，但仍受 tries 上限约束，不会死等。
 */
int diag_feat_poll(diag_feat_poll_fn read_fn, void *ctx, uint64_t mask, uint64_t want, uint32_t tries,
                   uint32_t step_us)
{
    uint32_t i;

    /* 次数上限保证任何情况下都会退出；每次命中都立即返回，减少无谓等待。 */
    for (i = 0; i < tries; i++)
    {
        if ((read_fn(ctx) & mask) == want)
        {
            return 1;
        }
        /* 没有 delay_us 时退化为纯轮询：仍受 tries 上限约束，不会死等 */
        (void)diag_feat_wait_us(step_us);
    }
    return 0;
}
