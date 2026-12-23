/**************************************************************************************************
 * Filename:   diag_ram.c
 * Purpose:    RAM 分区扫描 + 常量区（ROM）CRC 分片比对。
 *
 * 需求牵引（合同 CMIOT-202602458 R5.1 内存诊断 + 交付-2 ROM 读写检测）：
 *   R5.1 要求“对内存进行读写操作并验证数据一致性，确保内存访问的正确性”。单纯读写一
 *        个固定值很难发现地址译码错误、相邻存储单元互相干扰、某一位粘死等缺陷，所以本
 *        文件提供三种经典内存测试图样，并按时间片切分以适配运行期周期诊断：
 *          - GALPAT（Galloping Pattern，跳跃图样）：把整片铺成一种背景值，逐次把某一个
 *            存储单元改成相反值，检查其余单元是否仍保持背景值，再改回来；能发现地址
 *            冲突和单元间耦合故障。测试前备份整片、测试后恢复，所以可运行在上电阶段。
 *          - TRANS_GALPAT（取反型 GALPAT）：不整体重写，而是取反某个单元，比较“跳过
 *            该单元后其余单元的 CRC”是否不变，再恢复并确认 CRC 复原；适合不希望大面积
 *            改写内容的场景，代价是每个单元都要算多次 CRC，速度较慢。
 *          - MARCH13N：经典的 13N 顺序读写算法（N 为单元数，按不同方向反复读 0/1、
 *            写 1/0），对固定故障、转换故障、耦合故障覆盖更全；它会破坏性写入整片，
 *            只允许用于诊断库独占工作区。
 *       交付-2 还要求 ROM 读写检测：本文件对常量区（代码段/只读数据段）逐片计算 CRC，
 *       上电首轮存下基准值，之后每轮重新计算并比对；整个过程只读，不写常量区。
 *
 * 为什么必须“备份-测试-恢复”且放在临界区内：
 *   1) 工作区虽然由诊断库独占，但硬件上仍是普通 RAM，测试会临时改写其中的值；
 *      如果中断在“已改写、尚未恢复”之间插入并访问了该区域，就会读到错误数据。
 *      因此调度器保证整个时间片处于关中断的临界区中，本文件每次分片都完整恢复后再返回；
 *   2) 即使测试中途发现错误，也先恢复原始内容再返回错误码，避免把脏数据留在工作区；
 *   3) RAM 分片长度受备份缓冲区 1KB 上限约束（RAM_DIAG_MAX_SLICE=1024），且必须按
 *      8 字节对齐，否则按 uint64 读写会越界或触发非对齐访问。
 *
 * 硬件/配置约束：
 *   - port.ram_base/ram_len 必须是链接脚本划出的诊断独占段，不能与任务栈、堆、业务
 *     变量或 DMA 缓冲重叠；长度必须为 8 的倍数，否则移植检查直接拒绝；
 *   - port.rom_base/rom_len 应取代码段和只读数据段，运行期内容不变；若把会被业务改写
 *     的参数区圈进来，CRC 变化会被误报为 ROM 故障；
 *   - 分片 diagSize 必须 ≤1024 且为 8 的倍数；上电全诊断会在一次调用里扫完整区，
 *     运行期每次只推进一个分片，剩余量由 remainSize 记录，走完一轮自动回到起点；
 *   - 常量区 CRC 的数值依赖编译构建路径（目标机指令版与主机查表版结果不同），
 *     基准 CRC 只能在同一次构建、同一条路径内建立和比对，不能跨构建复用；
 *   - 本文件不负责开关中断、不负责校验地址是否落在工作区内，这些由调度器和配置层完成；
 *     调用方必须在临界区内调用，并且保证 addr..addr+len 在合法工作区内。
 *
 * 历史改动（为什么和原工程不同）：
 *   1) GALPAT 原来把 memset 放在逐单元循环内部，每验证一个单元都要重铺整片，512B 分片
 *      的写入量从约 1KB 涨到约 64KB，是周期超时的主要来源之一；现在把铺底提到循环外，
 *      判定完全等价（每轮仍是“整片清零/置满 + 单单元取反”）。
 *   2) 参数非法返回 ERR_RAM_PARA / ERR_CONST_RAM_PARA，原来一律返回 ERR_RAM，
 *      把配置错误和真实硬件故障混成同一个错误码，不方便定位。
 *   3) diagIntfConstRam 不再就地改写调用方传入的 mdb.addr（原实现把 CACHE_TO_UNCACHE
 *      的结果写回结构体，配置被静默篡改，下一轮分片基址会错）。
 *   4) 内部辅助函数改为 static，避免污染全局命名空间。
 *   5) 测试失败路径也做恢复写入，避免把脏数据留在被诊断区。
 *
 * 运行期只读与写工作区的边界：
 *   运行期允许写的内存只有 port.ram_base 起、长度 port.ram_len 的诊断独占工作区；
 *   常量区只读。GALPAT/MARCH13N 会临时改写工作区内容，因此每片都在关中断临界区内
 *   完成“备份-改写-校验-恢复”，并且恢复使用 memcpy 而不是依赖算法自己还原；
 *   这样即使中途发现错误提前返回，也不会把被改写的半成品数据留在工作区。
 *
 * 常见误解澄清：
 *   - “RAM 诊断”不是去测试业务内存，而是测试移植层划出的独占工作区，避免影响业务；
 *   - “ROM 诊断”不是真去写 ROM，而是反复计算常量区 CRC，发现运行中内容被篡改；
 *   - 两种检查都不依赖 libc 的动态内存分配，主机和板端使用同一套代码。
 *
 * 术语说明：
 *   - GALPAT / March13N 是内存测试图样名称，不是硬件模块；它们通过“读写序列 + 比对”
 *     暴露存储单元故障；
 *   - CRC（循环冗余校验）是一种把一段数据压缩成固定长度校验值的方法，用于快速判断
 *     内容有没有变化；
 *   - 未缓存地址（uncached）：绕过 CPU 缓存直接访问物理内存，避免测试时读到缓存旧值。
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

#define MEM_MAX_SIZE (1024) /* 与 RAM_DIAG_MAX_SLICE 一致：单个分片的备份缓冲容量 */
/*
 * 备份缓冲区：保存当前分片测试前的原始内容，测试结束（无论成功还是失败）都拷回去。
 * 做成静态数组而不是在栈上分配，是为了避免占用业务任务栈；库的所有时间片都在临界区
 * 内串行执行，因此多个诊断项不会并发使用它。
 */
static uint8_t s_backup[ MEM_MAX_SIZE ]; /* 备份被诊断单元的原始内容 */

/*
 * 打印内存错误位置：step 是分片内的 64 位单元下标（不是绝对地址），
 * expected/actual 给出期望值与读回值。日志格式保持简短，便于串口输出。
 */
static void report_error(uint32_t step, uint64_t expected, uint64_t actual)
{
    DIAG_LOG("diag: ram error at unit %u, expected 0x%lx, got 0x%lx\r\n", step, expected, actual);
}

/*
 * 向指定单元写入 value 后立即读回校验；不一致时报告错误并返回 -1。
 * March13N 中每个“写 1/写 0”步骤都调用它，确保写动作真正落到存储单元。
 */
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
 * GALPAT（跳跃图样）测试：整片先铺 0，再逐个单元写全 1，验证其它单元仍为 0 且
 * 当前单元确实为全 1；随后反向用全 1 背景、逐单元写 0 再做一遍。
 * 为什么这样能发现问题：如果地址译码错，写某个单元可能同时改到别的单元，检查“其它
 * 单元是否受影响”就会抓到；如果两个单元存在耦合，也会在这种单点翻转中暴露出来。
 * 注意：本函数会破坏分片原有内容，调用者必须先用 s_backup 备份并在结束后恢复。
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
 * 取反型 GALPAT：逐个把某个 64 位单元取反，比较“跳过该单元后其余单元的 CRC”是否
 * 与取反前相同，再取反恢复并确认 CRC 也恢复。原理是：地址译码/耦合故障会让取反一个
 * 单元时连带到其他单元，导致其余单元 CRC 改变。它不改写整片背景，适合不希望大面积
 * 改写的内存；代价是每个单元要算三次 CRC，耗时明显高于普通 GALPAT。
 * 注意：即使检测到不一致，也会先把该单元恢复原值再返回错误。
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

/*
 * March13N 测试主体：按 7 个阶段（共 13 次操作/单元）遍历整片，依次沿地址递增/递减
 * 方向执行“读 0、写 1、读 1、写 0”等组合，覆盖固定故障、状态转换故障和相邻单元
 * 耦合故障。传进来前调用者已把整片清零；该过程会破坏原内容，因此只能用于诊断库
 * 独占工作区，且外层负责备份与恢复。
 */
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

/*
 * RAM 诊断参数检查：在真正访问内存前把明显错误的配置挡掉。
 * 检查内容：结构体非空、模式只能是首轮全量或周期分片、长度和分片大小非零且为 8 的
 * 倍数、分片不超过备份缓冲区上限、剩余量不超过总长度、算法编号在支持范围内。
 * 返回 ERR_RAM_PARA 表示配置问题，不是内存硬件故障，便于上层区分。
 */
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

/*
 * 常量区（ROM）诊断参数检查：与 RAM 检查类似，但不限算法编号；长度、分片大小必须
 * 非零且 8 字节对齐，剩余量不能超过总长度。失败返回 ERR_CONST_RAM_PARA。
 */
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

/*
 * 执行一个 RAM 诊断时间片。
 *   - ST_INIT_MODE（上电全量）：先把剩余量复位为整区长度，循环扫完整个区间，
 *     全部结束后自动切到周期模式并重置进度，所以一次调用会跑完整区；
 *   - ST_CYCLE_MODE（运行期分片）：每次只处理 diagSize 字节（最后一片可能更短），
 *     剩余量为 0 时回到整区长度，准备下一轮。
 * 每个分片流程固定为：计算当前未缓存地址 -> 备份原始内容 -> 执行选定算法 ->
 * 无论成功失败都恢复原始内容；成功返回 0，算法发现不一致返回 ERR_RAM。
 * 注意：本函数必须在临界区内调用，且 addr..addr+len 必须完全落在移植层声明的
 * 独占工作区内，不能用于业务共享内存。
 */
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

        /*
         * 本片处理流程再强调一次：
         *   1) 把当前分片原始内容拷入 s_backup；
         *   2) 按所选算法改写并逐单元校验；
         *   3) 无论成功还是失败，都把 s_backup 原样拷回，保证工作区内容不变。
         * 分片地址使用未缓存转换，绕过 CPU 缓存直接访问存储单元，避免缓存命中掩盖
         * 真实内存故障；外层调度器已保证整个时间片处于关中断临界区。
         */
        memcpy(s_backup, (const void *)(uintptr_t)cur, size);

        /* 按板级/运行配置选择内存图样；任一算法失败都先恢复再返回 ERR_RAM。 */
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

        /* 测试通过也必须恢复原始内容，随后扣减剩余量，计算下一分片起始位置。 */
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

/*
 * 执行一个常量区（ROM）CRC 诊断时间片。
 *   - ST_INIT_MODE（上电首轮）：把剩余量复位为整区，逐步累加 CRC 直到整区算完，
 *     把结果保存为 baseCrc 基准，然后切到 ST_CYCLE_MODE；
 *   - ST_CYCLE_MODE（运行期）：每片只处理 diagSize 字节，累加到 tempCrc；一轮算完时
 *     与 baseCrc 比较，不一致返回 ERR_CONST_RAM，一致返回 0，并把进度复位到整区长度。
 * 常量区全程只读，不写任何字节；CRC 分片顺序与长度固定，保证每轮累计结果可与基准
 * 直接比较。失败时清空 tempCrc，避免残留值影响下一轮。
 * 调用方必须保证 addr..addr+len 是运行期不变的常量区，且本函数处于临界区中。
 */
uint64_t diagIntfConstRam(romDiag_t *rdp)
{
    uint32_t size  = 0u;
    uint32_t total = rdp->mdb.len;
    uint64_t cur;

    if (diag_rom_param_check(rdp) != 0)
    {
        return ERR_CONST_RAM_PARA;
    }

    if (rdp->mdb.mode == (uint32_t)ST_INIT_MODE) /* 首轮全量建基准 */
    {
        rdp->mdb.remainSize = total;
        rdp->tempCrc        = 0u;
    }

    while (1)
    {
        cur  = CACHE_TO_UNCACHE(rdp->mdb.addr) + (total - rdp->mdb.remainSize);
        size = (rdp->mdb.remainSize > rdp->mdb.diagSize) ? rdp->mdb.diagSize : rdp->mdb.remainSize;

        /*
         * 增量计算 CRC：本次结果 = 上一片结果继续吞入本片数据。
         * 分片顺序必须与上电建基准时完全一致，因此这里从 addr+已扫长度 顺序推进，
         * 不改变分片大小也不跳片，否则同样内容会得到不同的累计值。
         */
        rdp->tempCrc = calCrc32Append(rdp->tempCrc, (const uint8_t *)(uintptr_t)cur, size);
        rdp->mdb.remainSize -= size;

        if (rdp->mdb.remainSize == 0u) /* 一轮算完 */
        {
            rdp->mdb.remainSize = total;
            if (rdp->mdb.mode == (uint32_t)ST_CYCLE_MODE)
            {
                /* 运行期整轮算完才比对：单片结果不完整，提前比对会误报。 */
                if (rdp->tempCrc != rdp->baseCrc)
                {
                    DIAG_LOG("diag: rom crc changed, now=0x%x base=0x%x\r\n", rdp->tempCrc, rdp->baseCrc);
                    rdp->tempCrc = 0u;
                    return ERR_CONST_RAM;
                }
                rdp->tempCrc = 0u;
                return 0;
            }
            /* 上电首轮：把本轮 CRC 固化为基准，之后进入周期比对 */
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
