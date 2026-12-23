/**************************************************************************************************
 * Filename:   board_runtime.c
 * Purpose:    板端极简运行层：为独立的 main_board 可执行程序提供最小串口打印与
 *             memset/memcpy/strcmp 实现。它不替代真实板级 BSP，只保证程序能在
 *             启动代码完成基础初始化后链接运行，并可通过 UART0 输出诊断日志。
 *
 *             使用约束：
 *               1) UART0 需由 bootloader/前期启动代码完成时钟与波特率初始化；
 *               2) 本文件按 16550 兼容寄存器访问 UART0（基址来自芯片层 UART 表），
 *                  发送前等待 LSR 发送保持寄存器空标志，带有限等待避免串口未初始化时卡死；
 *               3) 真实板级工程若已有 vprintk 与内存函数，可通过 Makefile.board 覆盖
 *                  BOARD_SRCS，不编译本文件。
 * 合同需求:   交付-2 板端移植前提：提供日志输出和最小运行库，支撑 main_board 独立执行
 **************************************************************************************************/

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include "stdio.h"
#include "string.h"

#define BOARD_UART0_PHYS (0x1fe001e0ULL)
#define BOARD_UART0_BASE (0x8000000000000000ULL | BOARD_UART0_PHYS)
#define BOARD_UART_THR   (BOARD_UART0_BASE + 0u) /* 发送保持寄存器 */
#define BOARD_UART_LSR   (BOARD_UART0_BASE + 5u) /* 线路状态寄存器 */
#define BOARD_UART_THRE  (0x20u)                 /* LSR bit5：发送保持寄存器为空 */

/* 向 UART0 发送一个字节；等待标志时设置上限，避免串口未初始化导致启动卡死。 */
static void board_uart_putc(char ch)
{
    volatile uint8_t *lsr = (volatile uint8_t *)(uintptr_t)BOARD_UART_LSR;
    volatile uint8_t *thr = (volatile uint8_t *)(uintptr_t)BOARD_UART_THR;
    uint32_t          guard = 100000u;

    while (((*lsr) & BOARD_UART_THRE) == 0u)
    {
        if (--guard == 0u)
        {
            return;
        }
    }
    *thr = (uint8_t)ch;
}

/* 输出一个数字字符串，支持 10/16 进制、前导符号、字段宽度和左/右补位字符。 */
static void board_print_number(uint64_t value, uint32_t base, int upper, int width, char pad, int negative)
{
    static const char lower_digits[] = "0123456789abcdef";
    static const char upper_digits[] = "0123456789ABCDEF";
    const char       *digits = upper ? upper_digits : lower_digits;
    char              buf[32];
    int               len = 0;
    int               i;

    if (value == 0u)
    {
        buf[ len++ ] = '0';
    }
    while ((value != 0u) && (len < (int)sizeof(buf)))
    {
        buf[ len++ ] = digits[ value % base ];
        value /= base;
    }
    if (negative)
    {
        board_uart_putc('-');
    }
    if (pad == '0')
    {
        while (len < (width - (negative ? 1 : 0)))
        {
            board_uart_putc('0');
            width--;
        }
    }
    else
    {
        while (len < width)
        {
            board_uart_putc(' ');
            width--;
        }
    }
    for (i = len - 1; i >= 0; i--)
    {
        board_uart_putc(buf[ i ]);
    }
}

/*
 * 最小 printf 风格输出实现：覆盖诊断库和 main_board 使用的格式
 * %s/%c/%d/%i/%u/%x/%X/%p/%% 以及 0 填充和最小字段宽度，支持 l/ll 长度修饰符。
 * 不支持浮点，避免裸机程序引入额外代码与除法库依赖。
 */
int vprintk(const char *fmt, va_list ap)
{
    const char *p = fmt;
    int         count = 0;

    if (fmt == NULL)
    {
        return 0;
    }
    while (*p != '\0')
    {
        char pad = ' ';
        int  width = 0;
        int  long_cnt = 0;
        char spec;

        if (*p != '%')
        {
            board_uart_putc(*p++);
            count++;
            continue;
        }
        p++;
        if (*p == '0')
        {
            pad = '0';
            p++;
        }
        while ((*p >= '0') && (*p <= '9'))
        {
            width = (width * 10) + (*p - '0');
            p++;
        }
        while (*p == 'l')
        {
            long_cnt++;
            p++;
        }
        spec = *p++;
        if (spec == '\0')
        {
            break;
        }
        if (spec == '%')
        {
            board_uart_putc('%');
            count++;
        }
        else if (spec == 'c')
        {
            board_uart_putc((char)va_arg(ap, int));
            count++;
        }
        else if (spec == 's')
        {
            const char *s = va_arg(ap, const char *);
            int         n = 0;

            if (s == NULL)
            {
                s = "(null)";
            }
            while (s[ n ] != '\0')
            {
                board_uart_putc(s[ n++ ]);
            }
            count += n;
        }
        else if ((spec == 'd') || (spec == 'i'))
        {
            int64_t value;
            uint64_t mag;
            int      negative = 0;

            if (long_cnt >= 2)
            {
                value = va_arg(ap, long long);
            }
            else if (long_cnt == 1)
            {
                value = va_arg(ap, long);
            }
            else
            {
                value = va_arg(ap, int);
            }
            negative = (value < 0) ? 1 : 0;
            mag      = negative ? ((uint64_t)(-(value + 1)) + 1u) : (uint64_t)value;
            board_print_number(mag, 10u, 0, width, pad, negative);
            count += width;
        }
        else if ((spec == 'u') || (spec == 'x') || (spec == 'X'))
        {
            uint64_t value;
            uint32_t base = ((spec == 'u') ? 10u : 16u);

            if (long_cnt >= 2)
            {
                value = va_arg(ap, unsigned long long);
            }
            else if (long_cnt == 1)
            {
                value = va_arg(ap, unsigned long);
            }
            else
            {
                value = va_arg(ap, unsigned int);
            }
            board_print_number(value, base, (spec == 'X'), width, pad, 0);
            count += width;
        }
        else if (spec == 'p')
        {
            uintptr_t value = (uintptr_t)va_arg(ap, void *);

            board_uart_putc('0');
            board_uart_putc('x');
            board_print_number((uint64_t)value, 16u, 0, 0, ' ', 0);
            count += 2;
        }
    }
    return count;
}

void *memset(void *dst, int value, size_t count)
{
    uint8_t *p = (uint8_t *)dst;

    while (count-- != 0u)
    {
        *p++ = (uint8_t)value;
    }
    return dst;
}

void *memcpy(void *dst, const void *src, size_t count)
{
    uint8_t       *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;

    while (count-- != 0u)
    {
        *d++ = *s++;
    }
    return dst;
}

int strcmp(const char *left, const char *right)
{
    while ((*left != '\0') && (*left == *right))
    {
        left++;
        right++;
    }
    return (int)(unsigned char)*left - (int)(unsigned char)*right;
}
