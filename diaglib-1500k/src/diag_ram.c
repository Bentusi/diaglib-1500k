/**************************************************************************************************
 * Filename:   diag_ram.c
 * Purpose:    RAM 分区扫描 + 常量区（ROM）CRC 分片比对。
 * Source:     取自 src/diag/ram_diag.c，算法（GALPAT / TRANS_GALPAT / MARCH13N / CRC 增量）未改。
 * Change:     1) GALPAT 原来把 memset 放在逐单元循环内部，每验证一个单元都要重铺整片，
 *                512B 分片的写入量从 ~1KB 涨到 ~64KB，是周期超时的主要来源之一；
 *                现在把铺底提到循环外，判定完全等价（每轮仍是"整片清零/置满 + 单单元取反"）。
 *             2) 参数非法返回 ERR_RAM_PARA / ERR_CONST_RAM_PARA，原来一律返回 ERR_RAM，
 *                把配置错误和真实故障混成一码。
 *             3) diagIntfConstRam 不再就地改写调用方传入的 mdb.addr（原实现把
 *                CACHE_TO_UNCACHE 的结果写回结构体，配置被静默篡改）。
 *             4) 内部辅助函数改为 static，避免污染全局命名空间。
 *             5) 测试失败路径也做恢复写入，避免把脏数据留在被诊断区。
 * Note:       调用方（diag_sched）负责：整个时间片处于临界区内、且 rdp->mdb.addr..+len
 *             完全落在移植层声明的独占工作区内。
 * 合同需求:   R5.1 内存读写与数据一致性（GALPAT / 反 GALPAT / March13N）+ 交付内容中的 ROM 读写检测（常量区 CRC 分片）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include <stdint.h>
#include <string.h>

#include "ram_diag.h"
#include "errno_diag.h"
#include "diag_crc.h"
#include "diag_io.h"
#include "diag_internal.h"

#define MEM_MAX_SIZE (1024) /* 与 RAM_DIAG_MAX_SLICE 一致：备份缓冲容量 */

static uint8_t s_backup[ MEM_MAX_SIZE ]; /* 备份被诊断单元的原始内容 */

static void report_error(uint32_t step, uint64_t expected, uint64_t actual)
{
    DIAG_LOG("diag: ram error at unit %u, expected 0x%lx, got 0x%lx\r\n", step, expected, actual);
}

static int32_t write_and_check(uint64_t *addr, uint32_t step, uint64_t value)
{
    addr[ step ] = value;
    if (addr[ step ] != value)
    {
        report_error(step, value, addr[ step ]);
        return -1;
    }
    return 0;
}

/*
 * GALPAT：整片铺 0，逐个单元写全 1，验证其它单元不受影响；再反向铺满做一遍。
 * 捕捉地址译码错误与单元间耦合。
 */
static int64_t ram_diag_galpat(uint64_t *addr, uint32_t size)
{
    uint32_t i, j;
    uint32_t step = size / 8;

    /* 全 0 背景，逐单元写全 1 */
    memset(addr, 0, size);
    for (i = 0; i < step; i++)
    {
        addr[ i ] = 0xFFFFFFFFFFFFFFFFULL;
        for (j = 0; j < step; j++)
        {
            if (i == j)
            {
                continue;
            }
            if (addr[ j ] != 0)
            {
                report_error(j, 0, addr[ j ]);
                return -1;
            }
        }
        if (addr[ i ] != 0xFFFFFFFFFFFFFFFFULL)
        {
            report_error(i, 0xFFFFFFFFFFFFFFFFULL, addr[ i ]);
            return -1;
        }
        addr[ i ] = 0; /* 复位背景，供下一个单元使用 */
    }

    /* 全 1 背景，逐单元写全 0 */
    memset(addr, 0xff, size);
    for (i = 0; i < step; i++)
    {
        addr[ i ] = 0;
        for (j = 0; j < step; j++)
        {
            if (i == j)
            {
                continue;
            }
            if (addr[ j ] != 0xFFFFFFFFFFFFFFFFULL)
            {
                report_error(j, 0xFFFFFFFFFFFFFFFFULL, addr[ j ]);
                return -1;
            }
        }
        if (addr[ i ] != 0)
        {
            report_error(i, 0, addr[ i ]);
            return -1;
        }
        addr[ i ] = 0xFFFFFFFFFFFFFFFFULL;
    }

    return 0;
}

/*
 * 取反型 GALPAT：把某个单元取反，检查"其余单元 CRC"不变，再取反回来确认 CRC 复原。
 * 不破坏原有内容，适合业务共享内存区。代价是 CRC 计算量。
 */
static int64_t ram_diag_trans_galpat(uint64_t *addr, uint32_t size)
{
    uint32_t i;
    uint32_t step = size / 8;
    uint32_t S1, S2, S3;

    for (i = 0; i < step; i++)
    {
        S1 = crc32_compute_uint64_array(addr, step, i);
        addr[ i ] = ~addr[ i ];
        S2 = crc32_compute_uint64_array(addr, step, i);
        if (S1 != S2)
        {
            report_error(i, S1, S2);
            addr[ i ] = ~addr[ i ];
            return -1;
        }
        addr[ i ] = ~addr[ i ];
        S3 = crc32_compute_uint64_array(addr, step, i);
        if (S1 != S3)
        {
            report_error(i, S1, S3);
            return -1;
        }
    }

    return 0;
}

/* March13N：破坏性算法（要求全区初值为 0），只允许用于诊断库独占工作区 */
static int32_t march13n_test(uint64_t *addr, uint32_t size)
{
    uint32_t i;
    int32_t  ret  = 0;
    uint32_t step = size / 8;

    /* Step 1&2: ↓(r0, w1, r1, w0) x2 */
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        for (i = step; i-- > 0;)
        {
            if (addr[ i ] != 0)
            {
                report_error(i, 0, addr[ i ]);
                ret = -1;
            }
            ret &= write_and_check(addr, i, 1);
            if (addr[ i ] != 1)
            {
                report_error(i, 1, addr[ i ]);
                ret = -1;
            }
            ret &= write_and_check(addr, i, 0);
        }
    }

    /* Step 3: ↑(r0, w1) */
    for (i = 0; i < step; i++)
    {
        if (addr[ i ] != 0)
        {
            report_error(i, 0, addr[ i ]);
            ret = -1;
        }
        ret &= write_and_check(addr, i, 1);
    }

    /* Step 4: ↑(r1, w0) */
    for (i = 0; i < step; i++)
    {
        if (addr[ i ] != 1)
        {
            report_error(i, 1, addr[ i ]);
            ret = -1;
        }
        ret &= write_and_check(addr, i, 0);
    }

    /* Step 5: ↓(r0, w1) */
    for (i = step; i-- > 0;)
    {
        if (addr[ i ] != 0)
        {
            report_error(i, 0, addr[ i ]);
            ret = -1;
        }
        ret &= write_and_check(addr, i, 1);
    }

    /* Step 6: ↓(r1, w0) */
    for (i = step; i-- > 0;)
    {
        if (addr[ i ] != 1)
        {
            report_error(i, 1, addr[ i ]);
            ret = -1;
        }
        ret &= write_and_check(addr, i, 0);
    }

    /* Step 7: ↑(r0) */
    for (i = 0; i < step; i++)
    {
        if (addr[ i ] != 0)
        {
            report_error(i, 0, addr[ i ]);
            ret = -1;
        }
    }

    return ret;
}

static int32_t ram_diag_march13n(uint64_t *addr, uint32_t size)
{
    uint32_t i;
    uint32_t step = size / 8;

    for (i = 0; i < step; i++)
    {
        addr[ i ] = 0;
    }

    return march13n_test(addr, size);
}

int diag_ram_param_check(const ramDiag_t *rdp)
{
    if (rdp == NULL)
    {
        return ERR_RAM_PARA;
    }
    if ((rdp->mdb.mode != (uint32_t)ST_INIT_MODE) && (rdp->mdb.mode != (uint32_t)ST_CYCLE_MODE))
    {
        return ERR_RAM_PARA;
    }
    if ((rdp->mdb.len == 0) || (rdp->mdb.len % 8) || (rdp->mdb.diagSize == 0) || (rdp->mdb.diagSize % 8))
    {
        return ERR_RAM_PARA;
    }
    if (rdp->mdb.diagSize > RAM_DIAG_MAX_SLICE)
    {
        return ERR_RAM_PARA;
    }
    if (rdp->mdb.remainSize > rdp->mdb.len)
    {
        return ERR_RAM_PARA;
    }
    if (rdp->method > (uint32_t)MARCH13N_MODE)
    {
        return ERR_RAM_PARA;
    }
    return 0;
}

int diag_rom_param_check(const romDiag_t *rdp)
{
    if (rdp == NULL)
    {
        return ERR_CONST_RAM_PARA;
    }
    if ((rdp->mdb.mode != (uint32_t)ST_INIT_MODE) && (rdp->mdb.mode != (uint32_t)ST_CYCLE_MODE))
    {
        return ERR_CONST_RAM_PARA;
    }
    if ((rdp->mdb.len == 0) || (rdp->mdb.len % 8) || (rdp->mdb.diagSize == 0) || (rdp->mdb.diagSize % 8))
    {
        return ERR_CONST_RAM_PARA;
    }
    if (rdp->mdb.remainSize > rdp->mdb.len)
    {
        return ERR_CONST_RAM_PARA;
    }
    return 0;
}

uint64_t diagIntfRam(ramDiag_t *rdp)
{
    uint32_t size = 0u;
    uint64_t cur;

    if (diag_ram_param_check(rdp) != 0)
    {
        return ERR_RAM_PARA;
    }

    if (rdp->mdb.mode == (uint32_t)ST_INIT_MODE)
    {
        rdp->mdb.remainSize = rdp->mdb.len;
    }

    while (1)
    {
        cur  = CACHE_TO_UNCACHE(rdp->mdb.addr) + (rdp->mdb.len - rdp->mdb.remainSize);
        size = (rdp->mdb.remainSize > rdp->mdb.diagSize) ? rdp->mdb.diagSize : rdp->mdb.remainSize;

        /* 备份 -> 测试 -> 恢复：整段必须在临界区内，否则中断服务可能读到被改写的内容 */
        memcpy(s_backup, (const void *)(uintptr_t)cur, size);

        if (rdp->method == (uint32_t)GALPAT_MODE)
        {
            if (ram_diag_galpat((uint64_t *)(uintptr_t)cur, size) < 0)
            {
                memcpy((void *)(uintptr_t)cur, s_backup, size); /* 失败也要复原 */
                return ERR_RAM;
            }
        }
        else if (rdp->method == (uint32_t)TRANS_GALPAT_MODE)
        {
            if (ram_diag_trans_galpat((uint64_t *)(uintptr_t)cur, size) < 0)
            {
                memcpy((void *)(uintptr_t)cur, s_backup, size);
                return ERR_RAM;
            }
        }
        else if (rdp->method == (uint32_t)MARCH13N_MODE)
        {
            if (ram_diag_march13n((uint64_t *)(uintptr_t)cur, size) < 0)
            {
                memcpy((void *)(uintptr_t)cur, s_backup, size);
                return ERR_RAM;
            }
        }
        else
        {
            /* MISRA_C_2004：method 已在参数检查里限定，此处不应到达 */
        }

        memcpy((void *)(uintptr_t)cur, s_backup, size);

        rdp->mdb.remainSize -= size;

        if (rdp->mdb.remainSize == 0u) /* 走完一轮 */
        {
            rdp->mdb.mode = ST_CYCLE_MODE;
        }
        if (rdp->mdb.mode == (uint32_t)ST_CYCLE_MODE)
        {
            break;
        }
    }

    return 0;
}

uint64_t diagIntfConstRam(romDiag_t *rdp)
{
    uint32_t size  = 0u;
    uint32_t total = rdp->mdb.len;
    uint64_t cur;

    if (diag_rom_param_check(rdp) != 0)
    {
        return ERR_CONST_RAM_PARA;
    }

    if (rdp->mdb.mode == (uint32_t)ST_INIT_MODE) /* 首轮全量建基线 */
    {
        rdp->mdb.remainSize = total;
        rdp->tempCrc        = 0u;
    }

    while (1)
    {
        cur  = CACHE_TO_UNCACHE(rdp->mdb.addr) + (total - rdp->mdb.remainSize);
        size = (rdp->mdb.remainSize > rdp->mdb.diagSize) ? rdp->mdb.diagSize : rdp->mdb.remainSize;

        rdp->tempCrc = calCrc32Append(rdp->tempCrc, (const uint8_t *)(uintptr_t)cur, size);
        rdp->mdb.remainSize -= size;

        if (rdp->mdb.remainSize == 0u) /* 一轮算完 */
        {
            rdp->mdb.remainSize = total;
            if (rdp->mdb.mode == (uint32_t)ST_CYCLE_MODE)
            {
                if (rdp->tempCrc != rdp->baseCrc)
                {
                    DIAG_LOG("diag: rom crc changed, now=0x%x base=0x%x\r\n", rdp->tempCrc, rdp->baseCrc);
                    rdp->tempCrc = 0u;
                    return ERR_CONST_RAM;
                }
                rdp->tempCrc = 0u;
                return 0;
            }
            /* 上电首轮：把本轮 CRC 固化为基线，之后进入周期比对 */
            rdp->baseCrc  = rdp->tempCrc;
            rdp->mdb.mode = ST_CYCLE_MODE;
            rdp->tempCrc  = 0u;
            break;
        }

        if (rdp->mdb.mode == (uint32_t)ST_CYCLE_MODE) /* 周期模式一次只推进一片 */
        {
            break;
        }
    }

    return 0;
}
