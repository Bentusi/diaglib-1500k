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
 **************************************************************************************************/

#include <stddef.h>
#include <string.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/diag_config.h"

#define SIM_NOR_SIZE       (64u * 1024u)
#define SIM_NOR_BLK        (4096u)
#define SIM_MEDIA_BLK      (512u)
#define SIM_MEDIA_BLOCKS   (64u)

static uint8_t g_nor[ SIM_NOR_SIZE ];
static uint8_t g_media[ SIM_MEDIA_BLK * SIM_MEDIA_BLOCKS ];

/* 介质块号可以是 GP 分区里的绝对块号，模型按窗口取模存放，够演示读写与位翻转判定 */
#define SIM_MEDIA_SLOT(blk) ((uint32_t)(blk) % SIM_MEDIA_BLOCKS)

void sim_nor_reset(void)
{
    memset(g_nor, 0xFF, sizeof(g_nor));
}

void sim_media_reset(void)
{
    memset(g_media, 0, sizeof(g_media));
}

void sim_media_models_reset(void)
{
    sim_nor_reset();
    sim_media_reset();
}

/* ---- SPI NOR ---- */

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

void sim_nor_delay_ms(uint32_t ms)
{
    diag_sim_burn_us(ms * 1000u); /* 擦写耗时体现在模拟时基里，时间片预算才不会被低估 */
}

/* ---- SDIO / eMMC ---- */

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

void sim_media_delay_ms(uint32_t ms)
{
    diag_sim_burn_us(ms * 1000u);
}
