/**************************************************************************************************
 * Filename:   diag_feat_util.c
 * Purpose:    功能级诊断共用的移植层工具：忙等延时与带超时的轮询。
 *             为什么要统一：功能项都要"发激励 → 等响应 → 比对"，等待只能走移植层的
 *             delay_us（板上是 rdtime.d 忙等，主机模型里是虚拟时间推进），
 *             各文件自己写死循环会让超时口径不一致，也让"运行期不靠忙等拉长占用"这条
 *             约束无法集中核对。
 * 合同需求:   服务 R4.1/R6.2/R7.3/R8.3/R9.2/R12.2 的激励-等待-比对公共工具（忙等走 port.delay_us，带超时）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/diag_internal.h"

int diag_feat_can_wait(void)
{
    const diag_port_t *port = diag_int_port();
    return (port != NULL) && (port->delay_us != NULL);
}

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

int diag_feat_poll(diag_feat_poll_fn read_fn, void *ctx, uint64_t mask, uint64_t want, uint32_t tries,
                   uint32_t step_us)
{
    uint32_t i;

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
