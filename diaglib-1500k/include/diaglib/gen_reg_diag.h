#ifndef __GEN_REG_DIAG_H__
#define __GEN_REG_DIAG_H__

/**************************************************************************************************
 * Filename:   gen_reg_diag.h
 * Purpose:    通用寄存器诊断入口（实现见 src/asm/gen_reg_diag.S）。
 **************************************************************************************************/

#include <stdint.h>

uint64_t __gen_reg_diag(void);

#endif /* __GEN_REG_DIAG_H__ */
