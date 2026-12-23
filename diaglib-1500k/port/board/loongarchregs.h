/**************************************************************************************************
 * Filename:   loongarchregs.h
 * Purpose:    板端极简运行层使用的 LoongArch 控制状态寄存器访问封装。
 *             只提供 diag_port_template.c 需要的 CSR 读写和 CRMD 位定义；
 *             真实板级工程已有同名头文件时，可通过 Makefile.board 的 BOARD_BSP_DIR 覆盖。
 * 合同需求:   交付-2 板端移植前提：提供关中断/开中断所需的 CSR 访问能力
 **************************************************************************************************/

#ifndef __BOARD_LOONGARCHREGS_H__
#define __BOARD_LOONGARCHREGS_H__

#include <stdint.h>

#define LOONGARCH_CSR_CRMD 0x0           /* 当前模式寄存器：bit2 为全局中断使能 IE */
#define CSR_CRMD_IE        (1ULL << 2)

#define BOARD_LA_STR_(x) #x
#define BOARD_LA_STR(x)  BOARD_LA_STR_(x)

/*
 * CSR 指令要求寄存器号作为立即数编码，因此用两层字符串化宏把 CSR 宏展开成
 * 汇编里的十进制/十六进制常量，再拼进指令文本；这样调用方仍可写宏名。
 */
#define csr_readq(csr)                                                                                                 \
    ({                                                                                                                 \
        uint64_t __board_csr_val;                                                                                      \
        __asm__ __volatile__("csrrd %0, " BOARD_LA_STR(csr) : "=r"(__board_csr_val) : : "memory");                     \
        __board_csr_val;                                                                                               \
    })

#define csr_writeq(val, csr)                                                                                           \
    do                                                                                                                 \
    {                                                                                                                  \
        uint64_t __board_csr_val = (uint64_t)(val);                                                                    \
        __asm__ __volatile__("csrwr %0, " BOARD_LA_STR(csr) : : "r"(__board_csr_val) : "memory");                      \
    } while (0)

#endif /* __BOARD_LOONGARCHREGS_H__ */
