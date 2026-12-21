#ifndef __DIAG_PORT_H__
#define __DIAG_PORT_H__

/**************************************************************************************************
 * Filename:   diag_port.h
 * Purpose:    诊断库移植。库内所有对外部（时钟、中断、日志、内存工作区）的依赖
 **************************************************************************************************/

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

/* 临界区令牌：目标机为状态寄存器值，模拟环境可为 0 */
typedef uintptr_t diag_irq_flags_t;

typedef struct
{
    /* ---- 必选 ---- */

    /* 单调微秒时钟，用于时间片耗时核算。返回 0 也必须单调不回退。 */
    uint64_t (*now_us)(void);

    /* 关全局中断/开全局中断。时间片内所有诊断项必须被一对 enter/exit 完整包裹，
       保证指令诊断的上下文不被打断，且 RAM 备份-改写-恢复期间不被其它执行流读到脏数据。 */
    diag_irq_flags_t (*crit_enter)(void);
    void (*crit_exit)(diag_irq_flags_t flags);

    /* ---- 必选（数据区）---- */

    /* RAM 诊断工作区：必须由诊断库独占（独立段，不与业务数据/栈/算法共享）。
       库只在该区间内做写-读-恢复，越界即为配置错误。 */
    uint64_t ram_base;
    uint32_t ram_len;

    /* ROM/常量区诊断范围：上电首轮算基线 CRC，之后只读并比对。 */
    uint64_t rom_base;
    uint32_t rom_len;

    /* ---- 可选（置 NULL 则对应能力自动关闭）---- */

    /* 忙等延时。仅上电阶段允许使用，运行期时间片内不得依赖它拉长占用时间。 */
    void (*delay_us)(uint32_t us);

    /* 日志输出，printf 风格的 vsnprintf 变体。可为 NULL（静默）。
       目标机把已有的 vprintk(fmt, ap) 接上即可；实现方需自行保证不阻塞，
       因为运行期时间片是在临界区里调用的。 */
    void (*log)(const char *fmt, va_list ap);
} diag_port_t;

#endif /* __DIAG_PORT_H__ */
