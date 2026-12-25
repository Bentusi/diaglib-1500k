/**************************************************************************************************
 * Filename:   timer.h
 * Purpose:    板端极简运行层使用的计时器读取封装：通过 rdtime.d 读取 64 位稳定计数。
 *             2K1500 默认 100MHz，换算成微秒在 port/diag_port_template.c 中完成。
 * 合同需求:   交付-2 板端移植前提：为 R1.2/R10.2 及全部功能诊断提供单调时基
 **************************************************************************************************/

#ifndef __BOARD_TIMER_H__
#define __BOARD_TIMER_H__

#include <stdint.h>

/* 读取 LoongArch 稳定计数器；$zero 作为输入源表示读取稳定计数值。 */
static inline uint64_t drdtime(void)
{
    uint64_t val;

    __asm__ __volatile__("rdtime.d %0, $zero" : "=r"(val) : : "memory");
    return val;
}

#endif /* __BOARD_TIMER_H__ */
