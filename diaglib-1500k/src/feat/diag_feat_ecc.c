/**************************************************************************************************
 * Filename:   diag_feat_ecc.c
 * Purpose:    DDR 硬件 ECC 功能诊断：滚动采样内存控制器的可纠错/不可纠错错误计数，
 *             按"两次采样之间的增量"判定，而不是只看一次瞬时值。
 *             对应进度报告"DDR ECC 30%"里缺的功能部分（寄存器级只能证明计数寄存器可读）。
 *
 *             对硬件/系统的设计要求（缺任一条该项从清单里跳过，记为缺失）：
 *               1) DDR 必须带 ECC 位（x72 拓扑）且 bootloader 内存训练时使能了 ECC 校验。
 *                  未使能时计数器恒为 0，本项会通过但毫无意义——所以要求板级配置显式填
 *                  ecc->present=1 作为"业主确认已使能"的声明，不填即记为缺失。
 *               2) ECC 计数/状态寄存器上电后可读（不在 power-gated 域、未被 bootloader 关闭统计）。
 *               3) 计数寄存器基址：芯片层未与手册核对前为 0（本项自动禁用），
 *                  核对后填入 src/periph/diag_ddr_ecc.c，或由板级 ecc->cnt_base 覆盖。
 *               4) 计数语义按"累计值"处理（只比较增量）。若手册为"读清零/写清零"语义，
 *                  在本文件补一次清零即可，判定逻辑与本表都不用动。
 *               5) 位宽按芯片层表里的 bitwidth/mask 处理，计数溢出回绕在掩码内自然成立。
 *
 *             判定式：
 *               UE 增量 > 0                     → ERR_DDR_ECC（不可纠错，必须报）
 *               ce_warn == 0 且 CE 增量 > 0      → ERR_DDR_ECC（只允许"完全没有可纠错错误"）
 *               ce_warn  != 0 且 CE 累计 > ce_warn → ERR_DDR_ECC（劣化趋势超预算）
 *             本项纯只读、RUN 阶段执行，不忙等、不改任何寄存器。
 * 合同需求:   R5.2 硬件 ECC 的运行期监测（CE/UE 计数增量；“开启 ECC”本身属 bootloader 内存训练）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_io.h"
#include "diaglib/diag_internal.h"
#include "diaglib/errno_diag.h"

typedef struct
{
    uint64_t addr;
    uint32_t width;
    uint64_t mask;
} ecc_reg_t;

static ecc_reg_t s_ecc_ce;      /* 可纠错错误计数 */
static ecc_reg_t s_ecc_ue;      /* 不可纠错错误计数 */
static ecc_reg_t s_ecc_addr;    /* 最近一次出错地址（仅日志用，可为 0） */
static uint64_t  s_ecc_last_ce; /* 上一次采样的 CE 累计值 */
static uint64_t  s_ecc_last_ue;
static uint64_t  s_ecc_ce_total;  /* 本诊断累计观察到的 CE 增量 */
static uint64_t  s_ecc_ue_total;
static int       s_ecc_valid;   /* 计数寄存器已解析成功 */
static int       s_ecc_seeded;  /* 已建立首次采样基准 */

/* 基址：板级覆盖优先，其次芯片层默认（0 = 芯片层未确认） */
static uint64_t ecc_base(void)
{
    const diag_board_conf_t *board = diag_board();

    if ((board != NULL) && (board->ecc != NULL) && (board->ecc->cnt_base != 0))
    {
        return board->ecc->cnt_base;
    }
    return diag_ddr_ecc_base();
}

static int ecc_fetch(ecc_reg_t *out, const char *name)
{
    const reg_t *reg = diag_reg_lookup("ddr_ecc", name);
    uint64_t     base = ecc_base();

    out->addr   = 0;
    out->width  = 0;
    out->mask   = 0;
    if ((reg == NULL) || (base == 0))
    {
        return 0; /* 表项未核对（UNCONFIRMED）或基址未知 */
    }
    out->addr  = base + reg->addr;
    out->width = reg->bitwidth / 8u;
    out->mask  = reg->mask;
    return 1;
}

static uint64_t ecc_read(const ecc_reg_t *r)
{
    uint64_t v;

    if (r->addr == 0)
    {
        return 0;
    }
    if (r->width == 1u)
    {
        v = readb(r->addr);
    }
    else if (r->width == 2u)
    {
        v = readw(r->addr);
    }
    else if (r->width == 8u)
    {
        v = readq(r->addr);
    }
    else
    {
        v = readl(r->addr);
    }
    return v & r->mask;
}

/* 计数寄存器在掩码内做差，天然处理回绕 */
static uint64_t ecc_delta(uint64_t now, uint64_t prev, uint64_t mask)
{
    if (mask == 0)
    {
        return (now >= prev) ? (now - prev) : 0u;
    }
    return (now - prev) & mask;
}

static int ecc_fetch_all(void)
{
    int have_ce = ecc_fetch(&s_ecc_ce, "ecc_err_cnt");
    int have_ue = ecc_fetch(&s_ecc_ue, "ecc_uncorr_cnt");

    (void)ecc_fetch(&s_ecc_addr, "ecc_err_addr"); /* 可选：取不到只是少一条日志信息 */
    return (have_ce && have_ue) ? 1 : 0;
}

int diag_feat_ecc_ready(void)
{
    const diag_board_conf_t *board = diag_board();

    if ((board == NULL) || (board->ecc == NULL) || (board->ecc->present == 0))
    {
        return 0;
    }
    return ecc_fetch_all();
}

int diag_feat_ecc_exec(uint64_t arg, diag_phase_t phase)
{
    const diag_board_conf_t *board = diag_board();
    uint64_t                 ce, ue, d_ce, d_ue, ce_warn;

    (void)arg;
    if ((board == NULL) || (board->ecc == NULL) || (board->ecc->present == 0))
    {
        return 0;
    }
    if (!s_ecc_valid && (ecc_fetch_all() == 0))
    {
        if (phase == DIAG_PHASE_BOOT)
        {
            DIAG_LOG("diag: ddr ecc skipped, counter registers unconfirmed or base unknown\r\n");
        }
        return 0; /* 前提未成立：禁用而非误判，也不在每个运行片里重复刷屏 */
    }
    s_ecc_valid = 1;

    ce = ecc_read(&s_ecc_ce);
    ue = ecc_read(&s_ecc_ue);

    if (!s_ecc_seeded)
    {
        /* 首次采样：只记录基准，不对"上电前就已经存在的计数"负责
           （历史计数由 BOOT 阶段的 ue!=0 检查兜住） */
        s_ecc_seeded  = 1;
        s_ecc_last_ce = ce;
        s_ecc_last_ue = ue;
        if (ue != 0)
        {
            DIAG_LOG("diag: ddr ecc uncorrectable errors present: ue_cnt=%lu err_addr=0x%lx\r\n",
                     (unsigned long)ue, (unsigned long)ecc_read(&s_ecc_addr));
            return ERR_DDR_ECC;
        }
        return 0;
    }

    d_ce = ecc_delta(ce, s_ecc_last_ce, s_ecc_ce.mask);
    d_ue = ecc_delta(ue, s_ecc_last_ue, s_ecc_ue.mask);
    s_ecc_last_ce = ce;
    s_ecc_last_ue = ue;
    s_ecc_ce_total += d_ce;
    s_ecc_ue_total += d_ue;

    if (d_ue != 0)
    {
        DIAG_LOG("diag: ddr ecc uncorrectable error: ue_cnt=%lu delta=%lu err_addr=0x%lx\r\n", (unsigned long)ue,
                 (unsigned long)d_ue, (unsigned long)ecc_read(&s_ecc_addr));
        return ERR_DDR_ECC;
    }

    ce_warn = (board->ecc->ce_warn != 0u) ? (uint64_t)board->ecc->ce_warn : 0u;
    if ((ce_warn == 0u) ? (d_ce != 0) : (s_ecc_ce_total > ce_warn))
    {
        DIAG_LOG("diag: ddr ecc correctable error over budget: ce_cnt=%lu delta=%lu total=%lu warn=%lu\r\n",
                 (unsigned long)ce, (unsigned long)d_ce, (unsigned long)s_ecc_ce_total, (unsigned long)ce_warn);
        return ERR_DDR_ECC;
    }
    return 0;
}

/* 供主机自检核对：本诊断累计观察到的可纠错（which=1）/ 不可纠错错误次数 */
uint32_t diag_feat_ecc_totals(uint32_t which)
{
    return (uint32_t)((which == 1u) ? s_ecc_ce_total : s_ecc_ue_total);
}

/* 复位滚动基准：上电全诊断开始前调用，避免拿跨阶段的增量做判定 */
void diag_feat_ecc_reset(void)
{
    s_ecc_last_ce  = 0;
    s_ecc_last_ue  = 0;
    s_ecc_ce_total = 0;
    s_ecc_ue_total = 0;
    s_ecc_valid    = 0;
    s_ecc_seeded   = 0;
}
