#ifndef __RAM_DIAG_H__
#define __RAM_DIAG_H__

/**************************************************************************************************
 * Filename:   ram_diag.h
 * Purpose:    RAM / 常量区（ROM）诊断。
 *             诊断算法：
 *               GALPAT        对测试单元写全 1 / 全 0，检查同片其它单元不受影响
 *                             （捕捉地址译码/耦合故障）。写前整片备份，写完恢复。
 *               TRANS_GALPAT  取反一个单元，比较"其余单元 CRC"是否不变（不破坏内容，
 *                             无需备份，代价是 CRC 计算量）。
 *               MARCH13N      经典 13N 算法，破坏性写入 —— 只允许用于诊断库独占工作区。
 *             常量区只做 CRC 增量累加，一轮结束比对基准，全程只读。
 **************************************************************************************************/

#include <stdint.h>
#include "diag_api.h"

/* 与原工程同名的模式枚举 */
typedef enum
{
    GALPAT_MODE = 0,
    TRANS_GALPAT_MODE,
    MARCH13N_MODE
} RAM_DIAG_MODE;

typedef enum
{
    ST_INIT_MODE = 0, /* 首轮：全量 */
    ST_CYCLE_MODE     /* 周期：每次不超过 diagSize */
} stMode_e;

typedef struct
{
    uint64_t addr;       /* 诊断区起始地址（物理/未缓存地址均可，内部会做 CACHE_TO_UNCACHE） */
    uint32_t len;        /* 诊断区总长度 */
    uint32_t mode;       /* stMode_e */
    uint32_t diagSize;   /* 单个时间片诊断字节数（分片粒度） */
    uint32_t remainSize; /* 本轮剩余字节数，走完一轮自动复位 */
} memDiagBase_t;

typedef struct
{
    memDiagBase_t mdb;
    uint32_t      method; /* RAM_DIAG_MODE */
} ramDiag_t;

typedef struct
{
    memDiagBase_t mdb;
    uint32_t      baseCrc; /* 上电首轮算出的基准 CRC */
    uint32_t      tempCrc; /* 增量累加的临时 CRC */
} romDiag_t;

/* 分片上限：GALPAT 的备份缓冲为 1KB，超过即参数错误 */
#define RAM_DIAG_MAX_SLICE (1024u)

/*
 * 执行一个 RAM 时间片。
 * mode=ST_INIT_MODE 时一次调用跑完整区（上电全诊断用）；
 * mode=ST_CYCLE_MODE 时一次调用只推进 diagSize 字节（运行期分片用）。
 * 返回 0 通过；ERR_RAM / ERR_RAM_PARA。
 */
uint64_t diagIntfRam(ramDiag_t *rdp);

/*
 * 执行一个常量区 CRC 时间片。
 * mode=ST_INIT_MODE 时建立基准并切到 ST_CYCLE_MODE；
 * mode=ST_CYCLE_MODE 时推进一轮并在收尾时比对基准。全程只读。
 * 返回 0 通过；ERR_CONST_RAM / ERR_CONST_RAM_PARA。
 */
uint64_t diagIntfConstRam(romDiag_t *rdp);

/* 参数自检（调度器在建表时先校验，避免把配置错误拖到运行期） */
int diag_ram_param_check(const ramDiag_t *rdp);
int diag_rom_param_check(const romDiag_t *rdp);

#endif /* __RAM_DIAG_H__ */
