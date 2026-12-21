#ifndef __DIAG_INTERNAL_H__
#define __DIAG_INTERNAL_H__

/**************************************************************************************************
 * Filename:   diag_internal.h
 * Purpose:    diaglib-1500k 内部共享声明。状态所有权在 diag_sched.c，
 **************************************************************************************************/

#include <stdint.h>
#include "diag_api.h"
#include "diag_config.h"

/* 当前阶段（未 diag_init 时为 DIAG_PHASE_BOOT） */
diag_phase_t diag_int_phase(void);

/* 是否已完成 diag_init */
int diag_int_ready(void);

/* 取端口（未初始化返回 NULL） */
const diag_port_t *diag_int_port(void);

/* ---- 总体配置（src/diag_config.c）---- */

/* 校验端口与运行参数，把"调用方配置覆盖缺省"后的最终值写入 out；
   成功后板级配置即完成绑定（diag_board/diag_board_features 可读） */
int diag_config_load(const diag_port_t *port, const diag_config_t *cfg, diag_config_t *out);

/* 绑定板级配置并重算能力位（传 NULL 表示不裁剪，能力位回到"未知"） */
void diag_config_bind_board(const diag_board_conf_t *board);

/* 查某外设组的板级约束，未列出返回 NULL */
const diag_periph_conf_t *diag_board_periph(const char *group);

/* 某能力位是否具备（未绑定板级配置时一律为 0） */
int diag_board_feat(uint32_t bit);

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
