#ifndef __DIAG_SIM_H__
#define __DIAG_SIM_H__

/**************************************************************************************************
 * Filename:   diag_sim.h
 * Purpose:    主机模拟端口对外接口（仅 DIAG_HOST_SIM 构建可见）。
 **************************************************************************************************/

#include <stdint.h>
#include <stdarg.h>
#include "diaglib/diag_config.h"

/* 用库里的寄存器描述表建立"完美硬件"（必须在 diag_init 之前调用） */
void diag_sim_seed(void);

uint64_t diag_sim_reads(void);
uint64_t diag_sim_writes(void);
uint64_t diag_sim_run_reads(void);
uint64_t diag_sim_run_writes(void); /* 运行阶段落到硬件的写次数：期望恒为 0 */
void     diag_sim_clear_run_counters(void);

void     diag_sim_force(uint64_t addr, uint64_t val); /* 模拟寄存器被外部扰动 */
uint64_t diag_sim_val(uint64_t addr);

/* 供 diag_port_t 使用的四个回调 */
uint64_t       diag_port_now_us(void);
diag_irq_flags_t diag_port_crit_enter(void);
void           diag_port_crit_exit(diag_irq_flags_t flags);
void           diag_port_log(const char *fmt, va_list ap);
int            diag_port_crit_depth(void);
void           diag_sim_burn_us(uint32_t us); /* 让纯 CPU 诊断项也消耗模拟时间 */

#endif /* __DIAG_SIM_H__ */
