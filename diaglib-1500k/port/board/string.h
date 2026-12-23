/**************************************************************************************************
 * Filename:   string.h
 * Purpose:    板端极简运行层的最小 C 字符串/内存函数声明。
 *             诊断库在配置装载、常量区 CRC 等工作区处理中会调用 memset/memcpy/strcmp，
 *             裸机链接时不引入 libc，由 board_runtime.c 提供最小实现。
 * 合同需求:   交付-2 板端移植前提：提供诊断库运行所需的最小内存/字符串操作
 **************************************************************************************************/

#ifndef __BOARD_STRING_H__
#define __BOARD_STRING_H__

#include <stddef.h>

void *memset(void *dst, int value, size_t count);
void *memcpy(void *dst, const void *src, size_t count);
int   strcmp(const char *left, const char *right);

#endif /* __BOARD_STRING_H__ */
