/**************************************************************************************************
 * Filename:   sim_media.c
 * Purpose:    SPI NOR 与 SDIO/eMMC 介质内容的模型（主机模拟）。
 *             这两类介质在真实板卡上是通过板级工程提供的驱动钩子访问的
 *             （diag_spiflash_conf_t / diag_media_conf_t 里的 erase/write/read/delay_ms），
 *             所以本文件不需要挂 MMIO 行为回调，直接实现同名签名的钩子即可：
 *             演示程序把它们填进板级配置，就等于"这块板子接了一颗能擦写的 NOR 和一个能读写的介质"。
 *
 *             模型按真实介质语义实现，不是简单回环：
 *               - NOR 必须先擦后写：没擦过的扇区写入只能把 1 变 0（与实物一致），
 *                 所以 erase 未生效时回读必然不一致，能暴露"擦除钩子是空实现"这类集成错误；
 *               - 擦除后整扇区为 0xFF；
 *               - 介质按块读写，越界返回失败。
 *
 *             SIM_FAULT_NOR_STUCK    → 擦除后仍留 0 位（模拟扇区坏块/擦除失败）
 *             SIM_FAULT_NOR_CORRUPT  → 回读某字节被改写（模拟 SPI 时序/信号完整性问题）
 *             SIM_FAULT_MEDIA_CORRUPT→ 介质回读位翻转
 *
 *             地址与块号约定：
 *               - NOR 镜像大小 64KB，扇区 4KB；erase 要求地址按扇区对齐，否则返回 -1，
 *                 模拟真实 NOR 只能整扇区擦除的硬件约束；write/read 按字节访问。
 *               - SDIO/eMMC 模型用 64 个 512 字节块；诊断传入的块号可能是 GP 分区里的
 *                 绝对块号，模型按块数取模映射，便于演示读写而不要求完整分区表。
 *
 *             耗时模拟：
 *               delay_ms 钩子按毫秒推进虚拟时钟（1ms = 1000us），使功能诊断的擦写
 *               耗时计入调度时间窗预算；若板级驱动实际耗时更长，应调整配置或拆分。
 *
 *             故障注入位置：
 *               - NOR_STUCK 在擦除后把扇区第 8 字节写成 0，模拟擦除不彻底；
 *               - NOR_CORRUPT 在回读时把中间字节异或 0xA5；
 *               - MEDIA_CORRUPT 在介质回读时把 1/3 处字节异或 0x5A；
 *               这些位置刻意选在“模板有效数据范围内”，保证诊断比对能发现。
 **************************************************************************************************/

#include <stddef.h>
#include <string.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/diag_config.h"

/*
 * 模拟介质容量：NOR 64KB（16 个 4KB 扇区，足够诊断使用末尾两个扇区）；
 * 介质模型 64 块 × 512 字节（32KB），按块读写。
 * 这些容量只影响越界判断和取模，不改变诊断逻辑；真实板卡由驱动钩子访问真实芯片。
 */
#define SIM_NOR_SIZE       (64u * 1024u)
#define SIM_NOR_BLK        (4096u)
#define SIM_MEDIA_BLK      (512u)
#define SIM_MEDIA_BLOCKS   (64u)

static uint8_t g_nor[ SIM_NOR_SIZE ];
static uint8_t g_media[ SIM_MEDIA_BLK * SIM_MEDIA_BLOCKS ];

/*
 * 介质块号映射：诊断配置的块号可能是分区内绝对块号，模型按总块数取模，
 * 使任意块号都能落到 64 块模拟数组内；代价是不同绝对块号可能映射到同一槽，
 * 但单次诊断只在固定区域内读写，不会互相干扰。
 */
#define SIM_MEDIA_SLOT(blk) ((uint32_t)(blk) % SIM_MEDIA_BLOCKS)

/* 复位 NOR 内容：真实 NOR 擦除后全为 0xFF，初始镜像也按全 0xFF 表示“已擦除”。 */
void sim_nor_reset(void)
{
    memset(g_nor, 0xFF, sizeof(g_nor));
}

/* 复位介质内容为全 0，表示一块空白介质。 */
void sim_media_reset(void)
{
    memset(g_media, 0, sizeof(g_media));
}

/* 一次复位 NOR 和介质两个内容区，供 diag_sim_seed() 统一调用。 */
void sim_media_models_reset(void)
{
    sim_nor_reset();
    sim_media_reset();
}

/* ---- SPI NOR ---- */

/*
 * 擦除一个 NOR 扇区：
 *   - 地址必须小于 64KB 且按 4KB 对齐，否则返回 -1（模拟真器件拒绝非法擦除）；
 *   - 擦除后整扇区写 0xFF；
 *   - 若注入 NOR_STUCK 故障，再把扇区第 8 字节写成 0，模拟坏块/擦除失败，
 *     后续写入模板回读时就会不一致，诊断必须报错。
 */
int sim_nor_erase(uint32_t addr)
{
    uint32_t off = addr & (SIM_NOR_SIZE - 1u);
    uint32_t i;

    if ((addr >= SIM_NOR_SIZE) || ((addr % SIM_NOR_BLK) != 0u))
    {
        return -1; /* 未按扇区对齐的擦除请求，真设备会拒绝 */
    }
    for (i = 0; i < SIM_NOR_BLK; i++)
    {
        g_nor[ off + i ] = 0xFFu;
    }
    if ((diag_sim_faulted() & SIM_FAULT_NOR_STUCK) != 0)
    {
        g_nor[ off + 8u ] = 0x00u; /* 有一位擦不干净 */
    }
    return 0;
}

/*
 * 向 NOR 编程数据：按真实 NOR 语义只能把 1 写成 0（与当前内容按位与），
 * 不会把 0 变回 1；因此必须先擦除再写，否则回读会与写入模板不一致。
 * buf 为空或地址+长度超出 64KB 容量时返回 -1。
 */
int sim_nor_write(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    uint32_t off = addr & (SIM_NOR_SIZE - 1u);
    uint32_t i;

    if ((buf == NULL) || ((uint64_t)addr + len > SIM_NOR_SIZE))
    {
        return -1;
    }
    for (i = 0; i < len; i++)
    {
        /* NOR 编程只能把 1 写成 0：未擦的位写不回 1，与实物一致 */
        g_nor[ off + i ] = (uint8_t)(g_nor[ off + i ] & buf[ i ]);
    }
    return 0;
}

/*
 * 从 NOR 读出数据；若注入 NOR_CORRUPT 故障，把返回缓冲区中间字节异或 0xA5，
 * 模拟 SPI 时序/信号完整性问题导致的读回位翻转，供诊断比对发现。
 * 参数非法（空指针或越界）返回 -1。
 */
int sim_nor_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    uint32_t off = addr & (SIM_NOR_SIZE - 1u);
    uint32_t i;

    if ((buf == NULL) || ((uint64_t)addr + len > SIM_NOR_SIZE))
    {
        return -1;
    }
    for (i = 0; i < len; i++)
    {
        buf[ i ] = g_nor[ off + i ];
    }
    if ((diag_sim_faulted() & SIM_FAULT_NOR_CORRUPT) != 0)
    {
        buf[ len / 2u ] = (uint8_t)(buf[ len / 2u ] ^ 0xA5u);
    }
    return 0;
}

/* NOR 擦写/等待延时：按毫秒推进虚拟时钟，让调度器把擦写时间计入时间窗。 */
void sim_nor_delay_ms(uint32_t ms)
{
    diag_sim_burn_us(ms * 1000u); /* 擦写耗时体现在模拟时基里，时间片预算才不会被低估 */
}

/* ---- SDIO / eMMC ---- */

/*
 * 向 SDIO/eMMC 介质写一块数据：
 *   一次只能写不超过 512 字节（一块），更大长度由上层驱动拆分；空指针或超长返回 -1。
 *   块号经 SIM_MEDIA_SLOT 取模后写入模拟数组。
 */
int sim_media_write(uint32_t blk, const uint8_t *buf, uint32_t len)
{
    uint32_t off = SIM_MEDIA_SLOT(blk) * SIM_MEDIA_BLK;
    uint32_t i;

    if ((buf == NULL) || (len > SIM_MEDIA_BLK))
    {
        return -1; /* 超过块粒度的整段写由驱动层拆分，模型不接受 */
    }
    for (i = 0; i < len; i++)
    {
        g_media[ off + i ] = buf[ i ];
    }
    return 0;
}

/*
 * 从 SDIO/eMMC 介质读一块数据；若注入 MEDIA_CORRUPT 故障，把 1/3 处字节异或 0x5A，
 * 模拟介质位翻转，供诊断回读比对发现。长度超过一块或空指针返回 -1。
 */
int sim_media_read(uint32_t blk, uint8_t *buf, uint32_t len)
{
    uint32_t off = SIM_MEDIA_SLOT(blk) * SIM_MEDIA_BLK;
    uint32_t i;

    if ((buf == NULL) || (len > SIM_MEDIA_BLK))
    {
        return -1;
    }
    for (i = 0; i < len; i++)
    {
        buf[ i ] = g_media[ off + i ];
    }
    if ((diag_sim_faulted() & SIM_FAULT_MEDIA_CORRUPT) != 0)
    {
        buf[ len / 3u ] = (uint8_t)(buf[ len / 3u ] ^ 0x5Au);
    }
    return 0;
}

/* 介质读写/等待延时：毫秒转微秒推进虚拟时钟，计入时间片预算。 */
void sim_media_delay_ms(uint32_t ms)
{
    diag_sim_burn_us(ms * 1000u);
}
