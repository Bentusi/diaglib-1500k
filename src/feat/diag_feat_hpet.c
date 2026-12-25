/**************************************************************************************************
 * Filename:   diag_feat_hpet.c
 * Purpose:    定时精度功能诊断：把 HPET 主计数器的走数与移植层时基 now_us() 做滚动比对，
 *             换算成 ppm 与容差比较。验证"芯片计数器在数、且频率对得上"，
 *             这是寄存器级 HPET 自检（只读比对能力/配置寄存器）证明不了的那一半。
 *             对应进度报告"HPET/定时 60%"里缺的功能部分。
 *
 *             对硬件/系统的设计要求（缺任一条该项从清单里跳过，记为缺失）：
 *               1) HPET 主计数器在诊断期间必须计数：General Configuration bit0
 *                  ENABLE_CNF 为 0 时主计时器停走（手册 §18 位表），而引导程序
 *                  不保证置位——2026-12 目标板实测主计数器冻结即此因。本项在
 *                  BOOT 阶段若见 EN=0 会写 1 打开计数（合法的仅上电写，RUN 阶段
 *                  仍严格只读、幂等重 assert 不怕寄存器级写自检先后顺序）；
 *                  使能后仍不走数才判真故障。除此之外不 stop 计数器、不改 comparator。
 *               2) 主计数器频率 cnt_hz 必须由板级时钟树确认后填入 diag_hpet_cmp_conf_t：
 *                  LS2K1500 南桥 HPET 通常为 100MHz，填错会把"定时正常"判成"超差"。
 *                  若手册给出的能力寄存器 CounterClockPeriod 与该值不一致，以板级时钟树为准。
 *               3) 移植层 now_us() 必须单调且与时基真实流逝时间一致：
 *                  本诊断是"两个时钟互相核对"，它发现的是二者之一异常，无法指出是哪一个；
 *                  因此 CPU 时钟那一路另有 PWM 环回诊断（diag_feat_pwm.c）做交叉印证。
 *               4) 计数器位宽按芯片层表里 main_counter 的 mask 处理（LS2K1500 为 32-bit），
 *                  计数回绕按位宽自然成立，不需要额外的回绕补偿代码。
 *
 *             运行期约束（重要）：本项是纯只读项、RUN 阶段执行，
 *             所以判定窗口取"上一次访问到这一次访问的自然间隔"，
 *             绝不在时间片里忙等凑窗口——那会把 window_us 预算直接吃掉。
 *             间隔不足 window_us 时本次跳过（不判定、不报错），等下一次自然到期再比。
 * 合同需求:   R10.2 HPET 定时功能自检（主计数器增量 vs 移植层时基增量，滚动比 ppm；
 *             仅 BOOT 阶段允许置一次全局使能位，RUN 阶段严格只读）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_io.h"
#include "diaglib/diag_internal.h"
#include "diaglib/errno_diag.h"

/*
 * 滚动比对状态：主计数器地址/比较位/访问宽度在首次解析后缓存；
 * s_last_counter 与 s_last_now_us 保存上一次采样点，用来计算自然间隔内的增量；
 * s_hpet_last_ppm 保存最近一次偏差，供日志与主机自检核对。
 */
static uint64_t s_hpet_cnt_addr; /* 已解析的主计数器地址，0=未解析 */
static uint64_t s_hpet_cnt_mask; /* 主计数器的比较位，也用来处理计数回绕 */
static uint32_t s_hpet_cnt_w;
static uint64_t s_hpet_gc_addr;  /* general_config 地址（全局使能位 bit0），0=表里没有 */
static uint32_t s_hpet_gc_w;
static uint64_t s_last_counter;
static uint64_t s_last_now_us;
static uint64_t s_hpet_last_ppm; /* 最近一次实测偏差，供日志与主机自检核对 */

/*
 * 按名字解析 HPET 主计数器寄存器：返回 0 表示芯片层表未提供（未核对或该芯片
 * 没有此寄存器），调用方应禁用本项而不是报错误；成功时缓存地址、宽度和比较位。
 * 顺带解析 general_config（可为 0）：BOOT 阶段用它把 ENABLE_CNF 置起来。
 */
static int hpet_resolve(void)
{
    s_hpet_cnt_addr = diag_reg_addr("hpet", 0, "main_counter", &s_hpet_cnt_w, &s_hpet_cnt_mask);
    s_hpet_gc_addr  = diag_reg_addr("hpet", 0, "general_config", &s_hpet_gc_w, NULL);
    return (s_hpet_cnt_addr != 0) ? 1 : 0;
}

/* 按解析出的宽度读取主计数器当前值；宽度异常时按 32 位默认处理。 */
static uint64_t hpet_counter(void)
{
    if (s_hpet_cnt_w == 1u)
    {
        return readb(s_hpet_cnt_addr);
    }
    if (s_hpet_cnt_w == 2u)
    {
        return readw(s_hpet_cnt_addr);
    }
    if (s_hpet_cnt_w == 8u)
    {
        return readq(s_hpet_cnt_addr);
    }
    return readl(s_hpet_cnt_addr);
}

/* BOOT 阶段打开 HPET 全局使能：General Configuration bit0 ENABLE_CNF，
 * 手册 §18 位表——为 0 时主计时器停走（2026-12 目标板实测引导未置位，计数器冻结）。
 * 幂等：EN 已置起就不再写；只在 BOOT 调用，RUN 阶段仍严格只读。
 * 不还原：运行期滚动比对要求计数器持续走数；置 EN 只恢复"允许计数"，
 * 三个定时器的中断仍由各 Tn_INT_EN（复位 0）把关，不会打扰业务。
 * 放在每次 BOOT 执行前：即使寄存器级写自检稍后把 orig=0 还原回去，也会被重新置起。 */
static void hpet_boot_enable(void)
{
    uint64_t v;

    if (s_hpet_gc_addr == 0)
    {
        return; /* 表里没有 general_config：没有可自愈的使能位，按原前提处理 */
    }
    v = (s_hpet_gc_w == 8u) ? readq(s_hpet_gc_addr) : (s_hpet_gc_w == 1u) ? readb(s_hpet_gc_addr)
        : (s_hpet_gc_w == 2u)                                             ? readw(s_hpet_gc_addr)
                                                                          : readl(s_hpet_gc_addr);
    if ((v & 0x1u) == 0)
    {
        if (s_hpet_gc_w == 8u)
            writeq(v | 0x1u, s_hpet_gc_addr);
        else if (s_hpet_gc_w == 1u)
            writeb(v | 0x1u, s_hpet_gc_addr);
        else if (s_hpet_gc_w == 2u)
            writew(v | 0x1u, s_hpet_gc_addr);
        else
            writel(v | 0x1u, s_hpet_gc_addr);
        DIAG_LOG("diag: hpet global enable set during BOOT (bootloader left the counter stopped)\r\n");
    }
}

/*
 * 前提检查：板级已配置 HPET 比对参数（频率与容差非零），且芯片层能解析主计数器。
 * 本项只读，不需要 delay_us，因为判定窗口依靠两次自然访问之间的时间间隔。
 */
int diag_feat_hpet_ready(void)
{
    const diag_board_conf_t    *board = diag_board();
    const diag_hpet_cmp_conf_t *cfg;

    if ((board == NULL) || (board->hpet_cmp == NULL))
    {
        return 0;
    }
    cfg = board->hpet_cmp;
    if ((cfg->tol_ppm == 0) || (cfg->cnt_hz == 0))
    {
        return 0;
    }
    return hpet_resolve();
}

/*
 * HPET 与移植层时基滚动比对：
 *   1) 首次调用（s_last_now_us==0）只记录基准，不判定；
 *   2) 之后每次调用先看距上次已过去多久，不足判定窗口就跳过，绝不在片内忙等；
 *   3) 用 HPET 计数器增量与“频率 × 实际微秒间隔”折算的期望值比较，换算 ppm；
 *   4) 计数器完全不动或偏差超容差都返回 ERR_HPET_FUNC；其余情况返回 0。
 * 注意：该诊断比较两个时钟，只能发现二者之一异常，无法区分是 HPET 还是 CPU 时基
 * 的问题；CPU 时钟另有 PWM 环回诊断交叉印证。
 */
int diag_feat_hpet_exec(uint64_t arg, diag_phase_t phase)
{
    const diag_board_conf_t    *board = diag_board();
    const diag_hpet_cmp_conf_t *cfg;
    uint64_t                    counter, now, d_cnt, d_us, expected, diff, ppm, window;

    (void)arg;
    if (board == NULL)
    {
        return 0;
    }
    cfg = board->hpet_cmp;
    if ((cfg == NULL) || (cfg->tol_ppm == 0) || (cfg->cnt_hz == 0))
    {
        return 0;
    }
    if (hpet_resolve() == 0)
    {
        DIAG_LOG("diag: hpet compare disabled, chip table lacks main_counter\r\n");
        return 0; /* 表里没有：禁用而非误判 */
    }

    /* BOOT 阶段先自愈全局使能（见 hpet_boot_enable 注释），再采样比对；RUN 只读不写。 */
    if (phase == DIAG_PHASE_BOOT)
    {
        hpet_boot_enable();
    }

    /* 读取 HPET 当前计数和移植层当前微秒时间，作为本次采样的两端数据。 */
    counter = hpet_counter();
    now     = diag_now_us();

    /* BOOT 首轮（或本项第一次被调用）只立基准，不判定，避免把上电前的时间算入。 */
    if (s_last_now_us == 0ULL)
    {
        s_last_counter = counter;
        s_last_now_us  = now;
        return 0;
    }

    d_us  = now - s_last_now_us;
    window = (cfg->window_us != 0u) ? (uint64_t)cfg->window_us : DIAG_HPET_CMP_DEF_WINDOW_US;
    if (d_us < window)
    {
        /*
         * 自然间隔还没到判定窗口：本次不判定，也绝不忙等补齐。
         * 这样每次时间片耗时保持在微秒级，不会为了凑窗口吃掉主控周期预算。
         */
        return 0;
    }

    /* 计数器按表里的位宽自然回绕：先相减，再按比较位截断到有效范围 */
    d_cnt = (counter - s_last_counter) & s_hpet_cnt_mask;
    if (d_cnt == 0ULL)
    {
        DIAG_LOG("diag: hpet main counter not advancing: now_us=%lu window=%lu\r\n", (unsigned long)now,
                 (unsigned long)d_us);
        s_last_counter = counter;
        s_last_now_us  = now;
        return ERR_HPET_FUNC; /* 时基在走、计数器不动：HPET 停表或频率为 0 */
    }

    /*
     * 先更新采样基准再判定：无论本次是否超差，下次都从当前点继续滚动比较，
     * 避免同一段错误窗口被反复累计。
     */
    expected          = (cfg->cnt_hz * d_us) / 1000000u;
    s_last_counter    = counter;
    s_last_now_us     = now;
    /* 间隔过短时期望计数可能舍入为 0，此时 ppm 没有意义，跳过本次判定。 */
    if (expected == 0ULL)
    {
        return 0; /* 窗口太短，量化误差会盖过真实偏差：本次不判定 */
    }
    /* 绝对偏差 / 期望值换算 ppm，与板级容差比较。 */
    diff = (d_cnt > expected) ? (d_cnt - expected) : (expected - d_cnt);
    ppm  = (diff * 1000000u) / expected;
    s_hpet_last_ppm = ppm;
    if (ppm > (uint64_t)cfg->tol_ppm)
    {
        DIAG_LOG("diag: hpet vs timebase out of tolerance: d_cnt=%lu exp=%lu d_us=%lu ppm=%lu tol=%u\r\n",
                 (unsigned long)d_cnt, (unsigned long)expected, (unsigned long)d_us, (unsigned long)ppm,
                 cfg->tol_ppm);
        return ERR_HPET_FUNC;
    }
    return 0;
}

/* 供主机自检核对：最近一次 HPET 与移植层时基的偏差（ppm），未测过为 0。 */
uint64_t diag_feat_hpet_ppm(void)
{
    return s_hpet_last_ppm;
}

/*
 * 复位滚动基准：上电全诊断开始前由调度器调用，清掉上一次的采样点与偏差值。
 * 若不清理，重复上电或换板测试时会拿上一轮的旧时间点做差，得到与硬件无关的误报。
 */
void diag_feat_hpet_reset(void)
{
    s_last_counter = 0;
    s_last_now_us  = 0;
    s_hpet_last_ppm = 0;
}
