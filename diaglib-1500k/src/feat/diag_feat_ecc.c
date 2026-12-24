/**************************************************************************************************
 * Filename:   diag_feat_ecc.c
 * Purpose:    DDR 硬件 ECC 功能诊断：滚动采样内存控制器的可纠错/不可纠错错误计数，
 *             按"两次采样之间的增量"判定，而不是只看一次瞬时值。
 *             对应进度报告"DDR ECC 30%"里缺的功能部分（寄存器级只能证明计数寄存器可读）。
 *
 *             对硬件/系统的设计要求（缺任一条该项从清单里跳过，记为缺失）：
 *               1) DDR 必须带 ECC 位（x72 连接方式）且 bootloader 内存训练时使能了 ECC 校验。
 *                  未使能时计数器恒为 0，本项会通过但毫无意义——所以要求板级配置显式填
 *                  ecc->present=1 作为"业主确认已使能"的声明，不填即记为缺失。
 *               2) 手册 §12.6：ECC 功能只在 32 位内存模式（x72）下可用，板级声明与
 *                  硬件实际必须同时满足；本项另以 mc_ecc_set[33:32]==0x3 做硬件侧证据，
 *                  证据不足按"前提未满足"禁用（缺失非故障）。
 *               3) ECC 计数寄存器上电后可读（不在 power-gated 域、未被 bootloader 关闭统计）。
 *                  寄存器布局已按手册 §12.7 落表（mc_ecc_set 0x0600 / mc_ecc_cnt 0x0610
 *                  的 [15:8]/[23:16] / mc_ecc_cs_cnt 0x0618）。
 *               4) 计数语义按"累计值"处理（只比较增量）。若手册为"读清零/写清零"语义，
 *                  在本文件补一次清零即可，判定逻辑与本表都不用动。
 *               5) 位宽按芯片层表里的 bitwidth/mask 处理，字段右移对齐后按位数自然回绕。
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

/*
 * 单个 ECC 计数寄存器的解析结果：绝对地址、访问字节宽度、字段比较位（已右移对齐）
 * 与字段起始位移。地址/宽度/比较位都来自芯片层寄存器表（经 diag_reg_lookup 查得），
 * 因此不同芯片只要替换描述表即可，判定逻辑不变。
 */
typedef struct
{
    uint64_t addr;
    uint32_t width;
    uint64_t mask;  /* 归一化后的字段宽度（比较/回绕范围） */
    uint32_t shift; /* 字段在寄存器内的起始位 */
} ecc_reg_t;

/*
 * 运行期滚动监测状态：
 *   s_ecc_ce / s_ecc_ue / s_ecc_cs：CE/UE 计数字段与片选累计计数（可选）的解析结果；
 *   s_ecc_last_*：上一次采样值，用来做差得到增量；
 *   s_ecc_*_total：本诊断累计观察到的增量，用于 CE 预算判断和自检核对；
 *   s_ecc_valid：寄存器是否已经成功解析；
 *   s_ecc_seeded：是否已经记录过第一次采样，避免把上电前历史计数算成新增故障。
 */
static ecc_reg_t s_ecc_ce;      /* 可纠错错误计数（mc_ecc_cnt[15:8]） */
static ecc_reg_t s_ecc_ue;      /* 不可纠错错误计数（mc_ecc_cnt[23:16]） */
static ecc_reg_t s_ecc_cs;      /* 每片 CE 累计（mc_ecc_cs_cnt，仅日志用，可为 0） */
static uint64_t  s_ecc_last_ce; /* 上一次采样的 CE 累计值 */
static uint64_t  s_ecc_last_ue;
static uint64_t  s_ecc_ce_total;  /* 本诊断累计观察到的 CE 增量 */
static uint64_t  s_ecc_ue_total;
static int       s_ecc_valid;   /* 计数寄存器已解析成功 */
static int       s_ecc_seeded;  /* 已建立首次采样基准 */

/*
 * 获取 ECC 寄存器块基址：板级配置显式给出 cnt_base 时优先使用（便于不同板卡
 * 内存控制器地址差异），否则使用芯片层默认值；两者都没有（返回 0）表示当前
 * 芯片表尚未核对，本项按前提不足禁用。
 */
static uint64_t ecc_base(void)
{
    const diag_board_conf_t *board = diag_board();

    if ((board != NULL) && (board->ecc != NULL) && (board->ecc->cnt_base != 0))
    {
        return board->ecc->cnt_base;
    }
    return diag_ddr_ecc_base();
}

/*
 * 按寄存器名解析一个 ECC 计数器：从芯片层表取偏移/位宽/比较位，加上基址得到
 * 绝对地址。寄存器未确认、名字不存在或基址未知时返回 0 并清空输出。
 */
static int ecc_fetch(ecc_reg_t *out, const char *name)
{
    const reg_t *reg = diag_reg_lookup("ddr_ecc", name);
    uint64_t     base = ecc_base();

    /* 先清空输出，保证失败时调用方看到“不可用”而不是脏值。 */
    out->addr   = 0;
    out->width  = 0;
    out->mask   = 0;
    out->shift  = 0;
    if ((reg == NULL) || (base == 0) || (reg->mask == 0))
    {
        return 0; /* 表项不存在或基址未知 */
    }
    out->addr  = base + reg->addr;
    out->width = reg->bitwidth / 8u;
    /* 把字段掩码右移成"从 bit0 开始的计数宽度"，shift 记录字段起始位；
       mc_ecc_cnt 这类同一寄存器拆多个字段的表项由此共用读取代码。 */
    while (((reg->mask >> out->shift) & 1u) == 0u)
    {
        out->shift++;
    }
    out->mask = reg->mask >> out->shift;
    return 1;
}

/*
 * 按寄存器声明的字节宽度读取计数，并用 mask 截出需要比较的位。
 * 计数寄存器在硬件上可能是 8/16/32/64 位，访问宽度必须匹配，否则可能读到
 * 相邻寄存器或触发总线异常；mask 则把未定义位屏蔽掉，便于后续比较。
 */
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
    /* 先按原始位置截出字段（mask 已归一化，需要左移回 shift 位置），再右移对齐。 */
    return (v >> r->shift) & r->mask;
}

/*
 * 计算两次采样之间的增量：在 mask 限定的计数范围内做减法，天然处理计数器回绕。
 * 例如 16 位计数器从 0xFFFE 到 0x0002，按 16 位计数范围计算得到 4，而不是负数。
 */
static uint64_t ecc_delta(uint64_t now, uint64_t prev, uint64_t mask)
{
    if (mask == 0)
    {
        return (now >= prev) ? (now - prev) : 0u;
    }
    return (now - prev) & mask;
}

/*
 * 一次性解析 CE/UE 必需寄存器，并尝试解析可选的错误地址寄存器。
 * 返回 1 表示两个必需计数器都可用；地址寄存器取不到只是少一条日志信息，不影响判定。
 */
static int ecc_fetch_all(void)
{
    int have_ce = ecc_fetch(&s_ecc_ce, "mc_ecc_ce");
    int have_ue = ecc_fetch(&s_ecc_ue, "mc_ecc_ue");

    (void)ecc_fetch(&s_ecc_cs, "mc_ecc_cs_cnt"); /* 可选：取不到只是少一条日志信息 */
    return (have_ce && have_ue) ? 1 : 0;
}

/*
 * 硬件侧证据：mc_ecc_set[33:32]（ECC 相关功能使能）必须全置起，说明 bootloader
 * 训练时真的打开了 ECC（手册 §12.6/§12.7）。板级 present=1 只是业主声明，
 * 声明与硬件不一致时按"前提不足"禁用本项并给出日志，而不是拿恒 0 的计数器空转。
 */
static int ecc_hw_enabled(void)
{
    ecc_reg_t set;

    if (ecc_fetch(&set, "mc_ecc_set") == 0)
    {
        return 0;
    }
    return (ecc_read(&set) == set.mask) ? 1 : 0;
}

/*
 * 前提检查：板级配置显式声明 ECC 已由 bootloader 使能（present=1），且芯片层
 * 计数器寄存器可解析。未声明 present 视为板子没启用 ECC，本项禁用（缺失非错误）。
 */
int diag_feat_ecc_ready(void)
{
    const diag_board_conf_t *board = diag_board();

    if ((board == NULL) || (board->ecc == NULL) || (board->ecc->present == 0))
    {
        return 0;
    }
    if (!ecc_fetch_all())
    {
        return 0;
    }
    if (!ecc_hw_enabled())
    {
        DIAG_LOG("diag: ddr ecc skipped, mc_ecc_set shows ECC not enabled by bootloader\r\n");
        return 0;
    }
    return 1;
}

/*
 * ECC 监测执行：BOOT 首轮建立采样基准，之后每次运行期调用做增量判定。
 * 判定规则（见文件头）：出现新的不可纠错错误 UE 立即报错；可纠错错误 CE 按
 * ce_warn 预算判定，ce_warn=0 表示任何新增 CE 都算超限（避免把潜在劣化当正常）。
 * 本项只读寄存器和比较历史值，不写任何硬件、不忙等，可安全进入运行序列。
 */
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
        /*
     * 首次采样：只记录基准，不对“上电前就已经存在的计数”负责（历史计数由
     * BOOT 阶段的 ue!=0 检查兜住）。这样重复初始化时不会把上次累计值误当成本轮故障。
     */
        s_ecc_seeded  = 1;
        s_ecc_last_ce = ce;
        s_ecc_last_ue = ue;
        if (ue != 0)
        {
            DIAG_LOG("diag: ddr ecc uncorrectable errors present: ue_cnt=%lu cs_cnt=0x%lx\r\n",
                     (unsigned long)ue, (unsigned long)ecc_read(&s_ecc_cs));
            return ERR_DDR_ECC;
        }
        return 0;
    }

    /* 与上次采样做差得到本次新增 CE/UE；随后更新基准和累计值。 */
    d_ce = ecc_delta(ce, s_ecc_last_ce, s_ecc_ce.mask);
    d_ue = ecc_delta(ue, s_ecc_last_ue, s_ecc_ue.mask);
    s_ecc_last_ce = ce;
    s_ecc_last_ue = ue;
    s_ecc_ce_total += d_ce;
    s_ecc_ue_total += d_ue;

    /* 不可纠错错误意味着数据已损坏，无论预算如何都立即判定失败。 */
    if (d_ue != 0)
    {
        DIAG_LOG("diag: ddr ecc uncorrectable error: ue_cnt=%lu delta=%lu cs_cnt=0x%lx\r\n", (unsigned long)ue,
                 (unsigned long)d_ue, (unsigned long)ecc_read(&s_ecc_cs));
        return ERR_DDR_ECC;
    }

    /*
     * 可纠错错误按板级预算判定：ce_warn=0 代表不允许任何新增 CE；
     * 非 0 则比较累计 CE 是否超过预算，超过说明介质劣化趋势不可接受。
     */
    ce_warn = (board->ecc->ce_warn != 0u) ? (uint64_t)board->ecc->ce_warn : 0u;
    if ((ce_warn == 0u) ? (d_ce != 0) : (s_ecc_ce_total > ce_warn))
    {
        DIAG_LOG("diag: ddr ecc correctable error over budget: ce_cnt=%lu delta=%lu total=%lu warn=%lu\r\n",
                 (unsigned long)ce, (unsigned long)d_ce, (unsigned long)s_ecc_ce_total, (unsigned long)ce_warn);
        return ERR_DDR_ECC;
    }
    return 0;
}

/* 供主机自检核对：本诊断累计观察到的可纠错（which=1）/ 不可纠错错误次数。 */
uint32_t diag_feat_ecc_totals(uint32_t which)
{
    return (uint32_t)((which == 1u) ? s_ecc_ce_total : s_ecc_ue_total);
}

/*
 * 复位滚动基准：上电全诊断开始前由调度器调用，清掉上次运行的采样与累计值，
 * 同时把“寄存器已解析”标记清掉，让下一轮重新解析。这样连续跑多块板/重复初始化
 * 时不会拿上一轮的数据做差导致误报。
 */
void diag_feat_ecc_reset(void)
{
    s_ecc_last_ce  = 0;
    s_ecc_last_ue  = 0;
    s_ecc_ce_total = 0;
    s_ecc_ue_total = 0;
    s_ecc_valid    = 0;
    s_ecc_seeded   = 0;
}
