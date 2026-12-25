/**************************************************************************************************
 * Filename:   diag_feat_media.c
 * Purpose:    SDIO / eMMC 介质读写功能诊断：在板级划定的"诊断保留区"里写模板块 → 回读比对，
 *             验证控制器 → 总线 → 介质整条数据通路。一个文件同时服务两类介质
 *             （SD 卡座走 SDIO 控制器、板载 eMMC 走 eMMC 控制器），差异只在板级给了哪个钩子集。
 *             对应进度报告"SDIO/eMMC 40%"里缺的功能部分。
 *
 *             对硬件/系统的设计要求（缺任一条该项从清单里跳过，记为缺失）：
 *               1) 介质必须已由业务驱动完成上电初始化（卡已挂载 / eMMC 已切到高速时序），
 *                  本诊断不做上电、不改时序、不发 CMD6 切分区——只做一次读和一次写。
 *               2) 必须有一段可反复读写的诊断保留区（diag_base 为块号、diag_len 为字节数）：
 *                  eMMC 用 GP 分区（General Purpose Partition）划一段，SD 卡用不建文件系统的专用区域。
 *                  绝对不能落在文件系统元数据、固件镜像或参数区上，写了不可恢复。
 *               3) 写钩子必须按 blk_len 对齐整块写；库只按块边界访问，不会跨界写。
 *               4) 诊断期间该总线必须归诊断独占，不得有业务并发读写同一介质。
 *               5) 钩子在临界区内调用，必须忙等实现、不得阻塞、不得回落 RTOS 等待。
 *               6) 模板取互补两段，覆盖位 stuck-at 故障。
 *
 *             判定：任一次钩子返回非 0，或回读字节与模板不一致 → 该介质的功能错误码
 *             （SDIO 用 ERR_SDIO_FUNC，eMMC 用 ERR_EMMC_FUNC）。
 * 合同需求:   R12.2 SDIO / 板载 eMMC 读写自检（诊断保留区的互补模板块写-读比对）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_io.h"
#include "diaglib/diag_internal.h"
#include "diaglib/errno_diag.h"

#define MEDIA_PATTERN_BYTES (64u) /* 每次比对 64 字节模板，够暴露位故障又不拉长时片 */

/* 两段互补模板：同一位置取反，用来暴露存储单元位粘死或读写串扰故障。 */
static const uint8_t s_media_pat_a[ MEDIA_PATTERN_BYTES ] = {
    0xA5, 0x5A, 0xD8, 0x17, 0x3C, 0xC3, 0xE7, 0x09, 0x0F, 0xF0, 0x5A, 0xA5, 0x17, 0xD8, 0xC3, 0x3C,
    0x69, 0x96, 0xAA, 0x55, 0x5A, 0xA5, 0x3C, 0xC3, 0x0F, 0xF0, 0x96, 0x69, 0xC3, 0x3C, 0xF0, 0x0F,
    0x5A, 0xA5, 0xC3, 0x3C, 0x69, 0x96, 0xA5, 0x5A, 0x3C, 0xC3, 0x96, 0x69, 0x0F, 0xF0, 0xC3, 0x3C,
    0xAA, 0x55, 0xF0, 0x0F, 0x69, 0x96, 0x55, 0xAA, 0x0F, 0xF0, 0x5A, 0xA5, 0x96, 0x69, 0x3C, 0xC3
};
static const uint8_t s_media_pat_b[ MEDIA_PATTERN_BYTES ] = {
    0x5A, 0xA5, 0x27, 0xE8, 0xC3, 0x3C, 0x18, 0xF6, 0xF0, 0x0F, 0xA5, 0x5A, 0xE8, 0x27, 0x3C, 0xC3,
    0x96, 0x69, 0x55, 0xAA, 0xA5, 0x5A, 0xC3, 0x3C, 0xF0, 0x0F, 0x69, 0x96, 0x3C, 0xC3, 0x0F, 0xF0,
    0xA5, 0x5A, 0x3C, 0xC3, 0x96, 0x69, 0x5A, 0xA5, 0xC3, 0x3C, 0x69, 0x96, 0xF0, 0x0F, 0x3C, 0xC3,
    0x55, 0xAA, 0x0F, 0xF0, 0x96, 0x69, 0xAA, 0x55, 0xF0, 0x0F, 0xA5, 0x5A, 0x69, 0x96, 0xC3, 0x3C
};
static uint8_t s_media_rd[ MEDIA_PATTERN_BYTES ];

/*
 * 在指定块写入一段模板并回读比对：
 *   - 写钩子失败或读钩子失败直接返回对应介质的错误码；
 *   - 写后若板级提供 delay_ms 则等待编程完成；
 *   - 逐字节比较回读值与模板，第一个不一致处打印块号与偏移后判错。
 * 全部一致返回 0。
 */
static int media_probe_region(const diag_media_conf_t *md, uint32_t blk, const uint8_t *pat, int err)
{
    uint32_t i;

    if (md->write(blk, pat, MEDIA_PATTERN_BYTES) != 0)
    {
        DIAG_LOG("diag: media ch%u write blk %u failed\r\n", md->ch, blk);
        return err;
    }
    if (md->delay_ms != NULL)
    {
        md->delay_ms(1);
    }
    if (md->read(blk, s_media_rd, MEDIA_PATTERN_BYTES) != 0)
    {
        DIAG_LOG("diag: media ch%u read blk %u failed\r\n", md->ch, blk);
        return err;
    }
    for (i = 0; i < MEDIA_PATTERN_BYTES; i++)
    {
        if (s_media_rd[ i ] != pat[ i ])
        {
            DIAG_LOG("diag: media ch%u blk %u readback mismatch: off=%lu got=0x%02x exp=0x%02x\r\n", md->ch, blk,
                     (unsigned long)i, s_media_rd[ i ], pat[ i ]);
            return err;
        }
    }
    return 0;
}

/*
 * 介质诊断主体：
 *   1) 检查诊断保留区至少能放下 2 个块，放不下按前提不足返回 0；
 *   2) 第一块写模板 A 并回读；
 *   3) 第二块写模板 B 并回读（互补数据覆盖粘死位）；
 *   4) 再读一次第一块，确认后续写没有干扰前一块（暴露地址线/块寻序故障）。
 * 任一步失败返回对应介质的错误码。
 */
static int media_diag(const diag_media_conf_t *md, int err)
{
    uint32_t blk_len = (md->blk_len != 0u) ? md->blk_len : DIAG_MEDIA_DEF_BLK;
    uint32_t blocks  = md->diag_len / blk_len;
    uint32_t i;
    int      r;

    if (blocks < 2u)
    {
        DIAG_LOG("diag: media ch%u diag area too small, len=%u blk=%u\r\n", md->ch, md->diag_len, blk_len);
        return 0; /* 放不下两段互补模板：前提不足，不算故障 */
    }

    r = media_probe_region(md, md->diag_base, s_media_pat_a, err);
    if (r != 0)
    {
        return r;
    }
    r = media_probe_region(md, md->diag_base + 1u, s_media_pat_b, err);
    if (r != 0)
    {
        return r;
    }
    /* 再读一次第一段，确认写第二段没有把前一段带歪（地址线/块寻序故障会在这里暴露）。 */
    if (md->read(md->diag_base, s_media_rd, MEDIA_PATTERN_BYTES) != 0)
    {
        DIAG_LOG("diag: media ch%u re-read blk %u failed\r\n", md->ch, md->diag_base);
        return err;
    }
    for (i = 0; i < MEDIA_PATTERN_BYTES; i++)
    {
        if (s_media_rd[ i ] != s_media_pat_a[ i ])
        {
            DIAG_LOG("diag: media ch%u blk %u disturbed by later write: off=%lu got=0x%02x exp=0x%02x\r\n", md->ch,
                     md->diag_base, (unsigned long)i, s_media_rd[ i ], s_media_pat_a[ i ]);
            return err;
        }
    }
    return 0;
}

/*
 * 判断一类介质的板级前提是否齐备：配置非空、读写钩子都存在、诊断区长度非零。
 * 只检查配置，不访问硬件；返回 0 表示前提不满足（禁用而非故障）。
 * 缺配置通常意味着该板卡没有焊接这类介质或未预留诊断区，按“缺失”处理而非报错，
 * 这样同一套库可以直接复用到不同硬件裁剪版本上，不需要为每种板卡改判断逻辑。
 */
static int media_conf_ok(const diag_media_conf_t *md)
{
    return ((md != NULL) && (md->write != NULL) && (md->read != NULL) && (md->diag_len != 0u)) ? 1 : 0;
}

/*
 * 两类介质各占一个时间片、各占一个能力位：只接 eMMC 的板子不该因为“没焊 SD 卡座”
 * 被记成 SDIO 缺失却仍然跑了一次不存在的 SDIO 诊断。ready 只检查配置，不访问介质。
 * SDIO 与 eMMC 分别判断，现场可从能力协商结果直接看出缺的是哪一种介质，
 * 也避免建表阶段提前访问卡座或 eMMC 控制器。
 */
int diag_feat_sdio_ready(void)
{
    const diag_board_conf_t *board = diag_board();

    return ((board != NULL) && media_conf_ok(board->sdio_media)) ? 1 : 0;
}

/* eMMC 就绪判断与 SDIO 共用规则，只是改为检查 board->emmc_media 配置。 */
int diag_feat_emmc_ready(void)
{
    const diag_board_conf_t *board = diag_board();

    return ((board != NULL) && media_conf_ok(board->emmc_media)) ? 1 : 0;
}

/*
 * SDIO/eMMC 功能诊断公共执行包装：RUN 阶段直接跳过（介质读写会写存储介质，
 * 只允许在上电阶段做）；BOOT 阶段先检查配置，再按块探测模板写入/回读。
 * 介质写属于对存储内容的真实改写，因此周期诊断绝不能执行；
 * 上电阶段也只写板级划出的诊断保留区，不触碰文件系统、固件或参数区域。
 * 前提不全时返回 0（禁用不报错），err 是介质对应的功能错误码。
 */
static int media_feat_exec(const diag_media_conf_t *md, int err, diag_phase_t phase)
{
    if ((phase != DIAG_PHASE_BOOT) || !media_conf_ok(md))
    {
        return 0;
    }
    return media_diag(md, err);
}

/* SDIO 介质执行入口：把配置与错误码绑定后交给公共执行包装。 */
int diag_feat_sdio_exec(uint64_t arg, diag_phase_t phase)
{
    const diag_board_conf_t *board = diag_board();

    (void)arg;
    return (board != NULL) ? media_feat_exec(board->sdio_media, ERR_SDIO_FUNC, phase) : 0;
}

/* eMMC 介质执行入口：与 SDIO 共用逻辑，只是错误码不同。 */
int diag_feat_emmc_exec(uint64_t arg, diag_phase_t phase)
{
    const diag_board_conf_t *board = diag_board();

    (void)arg;
    return (board != NULL) ? media_feat_exec(board->emmc_media, ERR_EMMC_FUNC, phase) : 0;
}
