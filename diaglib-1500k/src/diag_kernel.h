#ifndef __DIAG_KERNEL_H__
#define __DIAG_KERNEL_H__

/**************************************************************************************************
 * Filename:   diag_kernel.h
 * Purpose:    CPU 侧诊断项（通用寄存器 / 指令集 / 芯片配置寄存器）的统一入口。
 *             源自 src/diag/diagnostic.c 的 diagIntfKernel / diagIntfReg / diagIntfConfReg。
 * Shape:      统一为 int fn(uint64_t arg, diag_phase_t phase)，与 peripheral_reg.h 里的
 *             diag_xxx_reg() 同签名，调度器即可用同一张表驱动所有诊断项。
 **************************************************************************************************/

#include <stdint.h>
#include "diag_api.h"

/* 指令类下标，与 inst_diag.S 的入口顺序一致 */
#define DIAG_INST_ARITHMETIC (0)
#define DIAG_INST_SHIFT      (1)
#define DIAG_INST_BITWISE    (2)
#define DIAG_INST_BRANCH     (3)
#define DIAG_INST_NORMAL_MEM (4)
#define DIAG_INST_BOUNDS_MEM (5)
#define DIAG_INST_ATOMIC_MEM (6)
#define DIAG_INST_CRC_CHECK  (7)
#define DIAG_INST_MISC       (8)
#define DIAG_INST_FLOAT      (9)
#define DIAG_INST_SLICES     (10) /* 每类一个不可拆分的时间片 */

extern const char *const diag_inst_names[ DIAG_INST_SLICES ];

/* 单类指令诊断，arg = DIAG_INST_* */
int diag_item_inst(uint64_t arg, diag_phase_t phase);

/* 通用寄存器诊断（r0~r31 回环 + 浮点通道搬运） */
int diag_item_gen_reg(uint64_t arg, diag_phase_t phase);

/* 芯片配置寄存器漂移比对（只读，比对基准） */
int diag_item_conf_reg(uint64_t arg, diag_phase_t phase);

/*
 * 芯片配置寄存器基准采集（纯读，把实测值写回表内 defaultv）：仅上电阶段执行一次。
 * 必须在其他诊断访问配置寄存器之前运行，后续运行期只拿这份基准与实时值比较。
 */
int diag_item_conf_reg_baseline(uint64_t arg, diag_phase_t phase);

#endif /* __DIAG_KERNEL_H__ */
