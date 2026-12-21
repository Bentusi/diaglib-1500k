#ifndef __DIAG_CRC_H__
#define __DIAG_CRC_H__

/**************************************************************************************************
 * Filename:   diag_crc.h
 * Purpose:    诊断库自带的 CRC 实现，去掉对 src/driver/crc32.c 的外部依赖，
 *             - 目标机：优先用 LoongArch 专用 CRC 指令（crc.w.b.w / crc.w.d.w）；
 *             - 主机模拟（DIAG_HOST_SIM）：退化为查表法，保证同一份逻辑可跑通。
 **************************************************************************************************/

#include <stdint.h>

/* 逐字节追加计算（常量区/ROM 诊断使用） */
uint32_t calCrc32Append(uint32_t init, const uint8_t *s, uint32_t len);

/* 对 uint64 数组计算 CRC，skip 位置的下标跳过（TRANS_GALPAT 使用） */
uint32_t crc32_compute_uint64_array(const uint64_t *data, uint32_t length, uint32_t skip);

#endif /* __DIAG_CRC_H__ */
