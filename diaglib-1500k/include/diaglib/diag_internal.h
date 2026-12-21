#ifndef __DIAG_INTERNAL_H__
#define __DIAG_INTERNAL_H__

/**************************************************************************************************
 * Filename:   diag_internal.h
 * Purpose:    diaglib-1500k 内部共享声明。状态所有权在 diag_sched.c，
 **************************************************************************************************/

#include <stdint.h>
#include "diag_api.h"
#include "diag_port.h"

/* 当前阶段（未 diag_init 时为 DIAG_PHASE_BOOT） */
diag_phase_t diag_int_phase(void);

/* 是否已完成 diag_init */
int diag_int_ready(void);

/* 取端口（未初始化返回 NULL） */
const diag_port_t *diag_int_port(void);

/* ---- 移植层包装：端口未提供对应回调时安全退化 ---- */

/* 无端口时返回 0，调用方据此跳过耗时核算 */
uint64_t diag_now_us(void);

/* 临界区：返回令牌。端口缺失时返回 0 且不做任何事（仅限主机模拟） */
diag_irq_flags_t diag_crit_enter(void);
void diag_crit_exit(diag_irq_flags_t flags);

/* 日志 */
void diag_log(const char *fmt, ...);

/* 写门禁计数（diag_io.h 的 DIAG_WRITE 使用）：
   对外的 diag_write_blocked_count()/diag_write_issued_count() 在 diag_api.h 声明 */

#endif /* __DIAG_INTERNAL_H__ */
