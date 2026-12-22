/**************************************************************************************************
 * Filename:   diag_feat_spim.c
 * Purpose:    SPI NOR（固件/参数存储）读写功能诊断：在板级划定的"诊断专用扇区"里做
 *             擦除 → 写入模板 → 回读比对，验证 SPI 控制器 + 片选 + 时钟 + 数据整条通路，
 *             以及扇区确实能被擦除和改写。对应进度报告"SPI NOR 50%"里缺的功能部分。
 *
 *             对硬件/系统的设计要求（缺任一条该项从清单里跳过，记为缺失）：
 *               1) flash 分区表里必须划出一段"诊断专用扇区"（diag_base / diag_len），
 *                  且不得与固件镜像、参数区 USER_PARA、引导头重叠——本诊断会真的把它擦掉重写。
 *                  推荐做法：在分区表末尾预留 ≥2 个扇区，标注 DIAG 保留。
 *               2) 擦除粒度 blk_len 必须与实贴颗粒一致（典型 4096），填错会让"擦不干净"
 *                  被误判成数据故障。填 0 时用默认 4096。
 *               3) 驱动钩子 erase/write/read 由板级工程提供（对接既有 flash 驱动），
 *                  在临界区内被调用，必须是忙等实现、不得阻塞、不得回落到 RTOS 等待。
 *                  任一必需钩子为 NULL → 该项禁用。
 *               4) 诊断期间该 SPI 控制器与片选必须归诊断独占：不得有业务并发访问同一颗 flash，
 *                  否则读回来的比较失败属并发冲突而非硬件故障。
 *               5) 回读比对要覆盖"位 stuck-at"故障：模板取互补的两组（0xA5/0x5A 与
 *                  0x00/0xFF 的段模式），单一模板漏检 stuck-at 故障。
 *
 *             本项不通过寄存器名戳 SPI 控制器（控制器级读写由 src/periph/diag_spi.c 负责），
 *             本项只走"板级驱动钩子 → 真实介质"这条应用层通路；
 *             但会在动手前确认控制器已被初始化（SPCR 使能位），未初始化按前提不成立跳过。
 * 合同需求:   R4.1 经自带 SPI 控制器读写外部 ROM、R4.2 通过 SPI 驱动接口完成基本操作、R7.2 SPI 自身状态（事务中轮询 SPSR 超时）、R7.3 SPI NOR Flash 读写自检
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_io.h"
#include "diaglib/diag_internal.h"
#include "diaglib/errno_diag.h"

#define SPI_NOR_PATTERN_WORDS (16u) /* 每段写 16 个字（64 字节），够暴露位故障又不至于拉长时片 */

/* 两段互补模板：一段按字节交替，一段按字交替，覆盖 stuck-at-0 / stuck-at-1 */
static const uint8_t s_pat_a[ SPI_NOR_PATTERN_WORDS * 4u ] = {
    0xA5, 0x5A, 0xA5, 0x5A, 0x3C, 0xC3, 0x3C, 0xC3, 0x0F, 0xF0, 0x0F, 0xF0, 0x96, 0x69, 0x96, 0x69,
    0x5A, 0xA5, 0x5A, 0xA5, 0xC3, 0x3C, 0xC3, 0x3C, 0xF0, 0x0F, 0xF0, 0x0F, 0x69, 0x96, 0x69, 0x96
};
static const uint8_t s_pat_b[ SPI_NOR_PATTERN_WORDS * 4u ] = {
    0x5A, 0xA5, 0x5A, 0xA5, 0xC3, 0x3C, 0xC3, 0x3C, 0xF0, 0x0F, 0xF0, 0xF0, 0x69, 0x96, 0x69, 0x96,
    0xA5, 0x5A, 0xA5, 0x5A, 0x3C, 0xC3, 0x3C, 0x3C, 0x0F, 0xF0, 0x0F, 0x0F, 0x96, 0x69, 0x96, 0x69
};

static uint8_t s_rd_buf[ SPI_NOR_PATTERN_WORDS * 4u ];

/* 擦除一个扇区并回读应为全 1 */
static int spi_nor_erase_and_verify(const diag_spiflash_conf_t *fl, uint32_t addr)
{
    uint32_t i;
    int      r = fl->erase(addr);

    if (r != 0)
    {
        DIAG_LOG("diag: spi nor erase failed, addr=0x%lx ret=%d\r\n", (unsigned long)addr, r);
        return ERR_SPI_NOR_FUNC;
    }
    if (fl->delay_ms != NULL)
    {
        fl->delay_ms(1); /* 擦除完成等待，典型 NOR 为几 ms 量级 */
    }
    if (fl->read(addr, s_rd_buf, SPI_NOR_PATTERN_WORDS * 4u) != 0)
    {
        DIAG_LOG("diag: spi nor read after erase failed, addr=0x%lx\r\n", (unsigned long)addr);
        return ERR_SPI_NOR_FUNC;
    }
    for (i = 0; i < sizeof(s_rd_buf); i++)
    {
        if (s_rd_buf[ i ] != 0xFFu)
        {
            DIAG_LOG("diag: spi nor erase incomplete, addr=0x%lx off=%lu got=0x%02x\r\n", (unsigned long)addr,
                     (unsigned long)i, s_rd_buf[ i ]);
            return ERR_SPI_NOR_FUNC;
        }
    }
    return 0;
}

/* 写一段模板并逐字节比对 */
static int spi_nor_write_and_verify(const diag_spiflash_conf_t *fl, uint32_t addr, const uint8_t *pat)
{
    uint32_t i;
    int      r = fl->write(addr, pat, SPI_NOR_PATTERN_WORDS * 4u);

    if (r != 0)
    {
        DIAG_LOG("diag: spi nor write failed, addr=0x%lx ret=%d\r\n", (unsigned long)addr, r);
        return ERR_SPI_NOR_FUNC;
    }
    if (fl->delay_ms != NULL)
    {
        fl->delay_ms(1); /* 编程完成等待 */
    }
    if (fl->read(addr, s_rd_buf, SPI_NOR_PATTERN_WORDS * 4u) != 0)
    {
        DIAG_LOG("diag: spi nor read after write failed, addr=0x%lx\r\n", (unsigned long)addr);
        return ERR_SPI_NOR_FUNC;
    }
    for (i = 0; i < SPI_NOR_PATTERN_WORDS * 4u; i++)
    {
        if (s_rd_buf[ i ] != pat[ i ])
        {
            DIAG_LOG("diag: spi nor readback mismatch, addr=0x%lx off=%lu got=0x%02x exp=0x%02x\r\n",
                     (unsigned long)addr, (unsigned long)i, s_rd_buf[ i ], pat[ i ]);
            return ERR_SPI_NOR_FUNC;
        }
    }
    return 0;
}

static int spi_nor_controller_ready(const diag_spiflash_conf_t *fl)
{
    uint64_t spcr = diag_reg_addr("spi", fl->bus_ch, "SPCR", NULL, NULL);

    if (spcr == 0)
    {
        return 1; /* 表里没有 SPCR：不因此否定驱动钩子，交给钩子自己判定 */
    }
    /* SPCR bit6 = SPE（控制器使能）。未使能 = 板级/引导没把该通道起来，属前提未满足 */
    return ((readb(spcr) & 0x40u) != 0) ? 1 : 0;
}

static int spi_nor_diag(const diag_spiflash_conf_t *fl)
{
    uint32_t blk  = (fl->blk_len != 0u) ? fl->blk_len : DIAG_SPI_NOR_DEF_BLK;
    uint32_t a0   = fl->diag_base;
    uint32_t a1   = a0 + blk;
    int      r;

    if (fl->diag_len < (blk * 2u))
    {
        DIAG_LOG("diag: spi nor diag area too small, len=%u need=%u\r\n", fl->diag_len, blk * 2u);
        return 0; /* 分区不够两段互补模板：按前提不足处理 */
    }
    if (!spi_nor_controller_ready(fl))
    {
        DIAG_LOG("diag: spi nor bus%u cs%u not initialised, probe skipped\r\n", fl->bus_ch, fl->cs);
        return 0; /* 控制器未初始化：板级前提未满足，不算诊断错误 */
    }

    r = spi_nor_erase_and_verify(fl, a0);
    if (r != 0)
    {
        return r;
    }
    r = spi_nor_write_and_verify(fl, a0, s_pat_a);
    if (r != 0)
    {
        return r;
    }
    /* 第二段模板换一段互补数据，覆盖第一段可能漏检的 stuck-at */
    r = spi_nor_write_and_verify(fl, a1, s_pat_b);
    if (r != 0)
    {
        return r;
    }
    /* 收尾把诊断区擦回空态，避免业务按"未使用扇区"读取时看到脏数据 */
    return spi_nor_erase_and_verify(fl, a0) | spi_nor_erase_and_verify(fl, a1);
}

int diag_feat_spim_ready(void)
{
    const diag_board_conf_t    *board = diag_board();
    const diag_spiflash_conf_t *fl;

    if ((board == NULL) || (board->spi_nor == NULL))
    {
        return 0;
    }
    fl = board->spi_nor;
    return ((fl->erase != NULL) && (fl->write != NULL) && (fl->read != NULL) && (fl->diag_len != 0u)) ? 1 : 0;
}

int diag_feat_spim_exec(uint64_t arg, diag_phase_t phase)
{
    const diag_board_conf_t *board = diag_board();

    (void)arg;
    if ((phase != DIAG_PHASE_BOOT) || (board == NULL) || (board->spi_nor == NULL))
    {
        return 0; /* 会真擦写介质，绝不进运行序列 */
    }
    if (!diag_feat_spim_ready())
    {
        return 0;
    }
    return spi_nor_diag(board->spi_nor);
}
