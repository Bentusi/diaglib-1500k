#ifndef __INST_DIAG_H__
#define __INST_DIAG_H__

/**************************************************************************************************
 * Filename:   inst_diag.h
 * Purpose:    指令类诊断的汇编入口声明（实现见 src/asm/inst_diag.S）。
 * Constraint: 这些函数直接操作 t0~t8/a0 等暂存寄存器并使用文件内 .data 暂存区 test_var，
 *               1) 不可重入、不可多核并发调用 —— 必须全程处于同一核的临界区中；
 *               2) 每个指令类作为一个不可拆分的时间片执xing
 **************************************************************************************************/

#include <stdint.h>

uint64_t __inst_arithmetic(void);
uint64_t __inst_shift(void);
uint64_t __inst_bitwise(void);
uint64_t __inst_branch(void);
uint64_t __inst_normal_mem_access(void);
uint64_t __inst_bounds_check_mem_access(void);
uint64_t __inst_atomic_mem_access(void);
uint64_t __inst_crc_check(void);
uint64_t __inst_misc(void);
uint64_t __inst_float_arithmetic(void);

/* inst_diag.S 中实际存在的汇编入口个数。
   原工程指令表有 11 项，多出的 barrier 一项在 inst_diag.S 里没有对应实现
   （原 inst_barrier() 直接 return 0），故调度表把它标为占位项，不计入本常量。 */
#define DIAG_INST_CLASS_COUNT (10)

#endif /* __INST_DIAG_H__ */
