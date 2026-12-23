/**************************************************************************************************
 * Filename:   stdio.h
 * Purpose:    板端极简运行层的打印接口声明。诊断库和 main_board.c 只依赖 vprintk，
 *             由同目录 board_runtime.c 通过 UART0 输出，避免裸机程序链接标准 C 库。
 * 合同需求:   交付-2 板端移植前提：提供库内日志与板端应用日志输出出口
 **************************************************************************************************/

#ifndef __BOARD_STDIO_H__
#define __BOARD_STDIO_H__

#include <stdarg.h>

/* 按 printf 风格格式化并输出到板载调试串口 UART0。 */
int vprintk(const char *fmt, va_list ap);

#endif /* __BOARD_STDIO_H__ */
