/**************************************************************************************************
 * Filename:   diag_feat_pwm.c
 * Purpose:    CPU 时钟环回功能诊断：一路 PWM 输出预计方波，另一路做输入计数，
 *             实测计数与预计计数的偏差换算成 ppm 与容差比较。
 *             对应进度报告"CPU 时钟 60%"里缺的那一半——寄存器级只能证明 PWM 控制器本身
 *             读写正常，证明不了"时钟树输出的频率是对的"，必须有一圈真实激励。
 *
 *             对硬件/系统的设计要求（缺任一条本项自动禁用，记为 absent）：
 *               1) 板上必须有 master PWM 输出直连到 slave PWM 输入的环回网络：
 *                  推荐 master 串 33Ω（实贴）后直连 slave 输入；跨板则走背板空载引脚并
 *                  在对端 0Ω 可选贴。未走线时不得把该项填进板级配置（填了也测不出意义）。
 *               2) master 与 slave 必须是两个不同通道，且都不得被业务占用：
 *                  诊断会改 ctrl（使能/分频）与 full/low（周期、占空），完事按原值恢复。
 *               3) slave 侧通道必须具备脉冲测量能力：LS2K1500 已按手册 §17.4.2 确认——
 *                  CTRL.CAPTE(bit8)=1 后，硬件把每个完整输入周期的时钟数锁存进
 *                  full_buffer；无需额外计数器寄存器（早期工程臆想的 in_count/cap_ctrl
 *                  偏移 0x20/0x24 在本芯片不存在，已从芯片层表删除）。
 *               4) master 的输入时钟 src_clk_hz 必须随板级时钟树确认填入配置：
 *                  master 与 slave 共用同一 PWM 输入时钟，判定即拿 full_buffer 锁存的
 *                  周期数与 src_clk_hz / freq_hz 比较；src_clk_hz 填错会把"时钟正常"判成"超差"。
 *               5) 门控时间 gate_us 必须 ≤ 单次时间片预算，且移植层须提供 delay_us；
 *                  整个测量在上电阶段的临界区内完成，中断延迟上限因此等于 gate_us。
 *               6) 方波占空比按 50% 输出；§17.4.2 要求至少走完 2 个输入周期后
 *                  full_buffer 才是有效值，因此 gate_us × freq_hz 必须 ≥ 2×10^6，
 *                  不满足时本项按"配置不足"禁用。
 *               7) 容差下限来自周期锁存的 ±1 时钟量化误差：
 *                  1 个时钟折合 src_clk_hz/freq_hz 分之一，即 1e6/(src_clk_hz/freq_hz) ppm。
 *                  例：100MHz 输入、1kHz 环回 → 期望周期计数 100000，量化下限 10ppm。
 *                  期望周期计数过小（<1000）时量化误差会盖过真实频偏，本项按配置不足禁用。
 *
 *             判定式：|full_buffer 锁存值 - src_clk_hz/freq_hz| × 1e6 / 期望值 > tol_ppm → ERR_PWM_FUNC。
 * 合同需求:   R1.1 时钟诊断通过时钟环回检测实现、R1.2 一路 PWM 输出方波 + 另一路接收环回（2K1500 无内部环回位，环回靠板级直连走线）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_io.h"
#include "diaglib/diag_internal.h"
#include "diaglib/errno_diag.h"

/* PWM CTRL 位定义（手册 §17.3 已核对）：bit0=EN 计数使能，bit8=CAPTE 脉冲测量模式。
   本诊断的做法是"清掉除使能/测量外的所有位"，按最裸的一次计数输出，避免依赖分频位。 */
#define PWM_CTRL_ENABLE  (0x001u)
#define PWM_CTRL_CAPTE   (0x100u)

#define PWM_MIN_TICKS    (1000u) /* 期望周期计数低于此值时 ±1 时钟量化误差过大，按配置不足禁用 */

static uint64_t s_pwm_last_counts; /* 最近一次实测的周期锁存值（时钟数），供日志与主机自检核对 */

/*
 * 一个 PWM 通道需要访问的寄存器地址集合：控制、周期、低电平占比。
 * 所有地址都通过“组名 + 寄存器名”从芯片层描述表解析，
 * 本文件不写死任何偏移，换芯片时只换寄存器表。
 */
typedef struct
{
    uint64_t ctrl;
    uint64_t full;
    uint64_t low;
} pwm_regs_t;

/*
 * 解析指定通道的寄存器地址。任一必需地址缺失返回 0，
 * 表示该芯片/板级前提不成立，调用方应把本项禁用而不是报硬件故障。
 */
static int pwm_fetch(uint64_t ch, pwm_regs_t *r)
{
    /* 按名字取地址；未与手册核对或表里没有的项会返回 0。 */
    r->ctrl = diag_reg_addr("pwm", ch, "ctrl", NULL, NULL);
    r->full = diag_reg_addr("pwm", ch, "full_buffer", NULL, NULL);
    r->low  = diag_reg_addr("pwm", ch, "low_buffer", NULL, NULL);
    return ((r->ctrl != 0) && (r->full != 0) && (r->low != 0)) ? 1 : 0;
}

/*
 * 环回测量核心（手册 §17.4.2 脉冲测量模式）：
 *   master 按 full/low 输出 50% 占空方波，slave 置 CTRL.CAPTE 后硬件把每个
 *   完整输入周期的时钟数锁存进 full_buffer；门控结束后读回的锁存值与
 *   src_clk_hz/freq_hz 比较，偏差超过容差即判时钟树故障。
 * 步骤与原因：
 *   1) 设置 master 周期寄存器为“输入时钟 / 期望频率”，低电平为半周期（50% 占空）；
 *   2) slave 写 EN|CAPTE 进入测量模式，随后使能 master 输出；
 *   3) 用移植层延时等待 gate_us（至少覆盖 2 个输入周期，锁存值才有效）；
 *   4) 先读锁存结果、再按备份恢复 slave/master 现场；
 *   5) 无论测量成功、失败还是提前退出，都要把改动过的寄存器写回原值。
 * 返回值：0 通过，1 频率超差（含环回线断开导致锁存为 0），-1 前提不足（禁用，不报错）。
 */
static int pwm_measure(const diag_pwm_loop_conf_t *cfg, uint64_t *counts, uint64_t *elapsed_us)
{
    pwm_regs_t m, s;
    uint64_t   t0, t1, expected, diff, ppm;

    if ((pwm_fetch(cfg->master_ch, &m) == 0) || (pwm_fetch(cfg->slave_ch, &s) == 0))
    {
        DIAG_LOG("diag: pwm loopback disabled, chip table lacks ctrl/full/low\r\n");
        return -1; /* 前提不成立：按禁用处理，不报错 */
    }

    /*
     * 备份将要改写的寄存器原值：master 的 ctrl/full/low 与 slave 的 ctrl。
     * 任何返回路径（包括中途参数不足）都要保证把原配置写回去，避免影响业务 PWM。
     */
    {
        uint64_t m_ctrl = readl(m.ctrl), m_full = readl(m.full), m_low = readl(m.low);
        uint64_t s_ctrl = readl(s.ctrl);
        uint64_t gate   = (cfg->gate_us != 0) ? cfg->gate_us : DIAG_PWM_LOOP_DEF_GATE_US;
        uint64_t period = (uint64_t)cfg->src_clk_hz / (uint64_t)cfg->freq_hz; /* 期望周期时钟数 */

        /* 输入时钟必须至少能分出 2 个计数周期，否则无法产生 50% 占空方波。 */
        if (period < 2u)
        {
            DIAG_LOG("diag: pwm loopback disabled, src_clk %uHz cannot divide to %uHz\r\n", cfg->src_clk_hz,
                     cfg->freq_hz);
            return -1;
        }
        /* 期望周期计数太小：±1 时钟量化误差会盖过真实频偏，测了也不可信，按配置不足禁用。 */
        if (period < PWM_MIN_TICKS)
        {
            DIAG_LOG("diag: pwm loopback disabled, period ticks too small (expect=%lu < %u)\r\n",
                     (unsigned long)period, PWM_MIN_TICKS);
            return -1;
        }
        /* §17.4.2：锁存值要连续测过 2 个周期才有效，门控窗必须装得下 2 个输入周期。 */
        if ((gate * (uint64_t)cfg->freq_hz) < 2000000u)
        {
            DIAG_LOG("diag: pwm loopback disabled, gate too short for 2 periods (gate=%luus freq=%uHz)\r\n",
                     (unsigned long)gate, cfg->freq_hz);
            return -1;
        }
        /* 配置波形：full 决定总周期，low 决定低电平长度；slave 进入测量模式后再开 master。 */
        writel(period, m.full);
        writel(period / 2u, m.low);
        writel(PWM_CTRL_ENABLE | PWM_CTRL_CAPTE, s.ctrl);
        writel(PWM_CTRL_ENABLE, m.ctrl); /* 清掉模式位，只留使能，按原始时钟计数 */

        /* 记录门控窗口的实际起止时间：仅用于日志与量化核算，判定基准是周期锁存值。 */
        t0 = diag_now_us();
        (void)diag_feat_wait_us((uint32_t)gate);
        t1 = diag_now_us();

        /* 先取测量结果，再按备份恢复现场；full_buffer 锁存在最后一次完整下跳变。 */
        *counts     = readl(s.full);
        *elapsed_us = t1 - t0;

        writel(s_ctrl, s.ctrl); /* 退出测量模式 */
        writel(m_ctrl, m.ctrl);
        writel(m_full, m.full);
        writel(m_low, m.low);

        /*
         * 期望值取 master 的名义周期时钟数：master/slave 共用 src_clk_hz，
         * 环回路径完整时锁存值 = src_clk_hz / freq_hz；环回断线则锁存保持初值
         * 或 0，偏差同样超限——“没连上”与“频率错”都按故障处理，由日志区分现场。
         */
        expected = period;
    }

    /* 计算相对偏差 ppm（百万分之一）：偏差绝对值 / 期望值 × 1e6。 */
    diff = (*counts > expected) ? (*counts - expected) : (expected - *counts);
    ppm  = (diff * 1000000u) / expected;
    if (ppm > (uint64_t)cfg->tol_ppm)
    {
        DIAG_LOG("diag: pwm loopback freq out of tolerance: period=%lu exp=%lu ppm=%lu tol=%u window=%luus\r\n",
                 (unsigned long)*counts, (unsigned long)expected, (unsigned long)ppm, cfg->tol_ppm,
                 (unsigned long)*elapsed_us);
        return 1; /* 测出故障 */
    }
    return 0;
}

/*
 * 前提检查（不访问硬件寄存器）：板级配置存在、移植层有延时能力、master/slave
 * 通道不同、时钟/频率/容差参数非零且可分频、芯片层表能解析所需寄存器。
 * 任一条件不满足返回 0，调度器据此不建立功能时间片（缺项=禁用）。
 */
int diag_feat_pwm_ready(void)
{
    const diag_board_conf_t *board = diag_board();
    const diag_pwm_loop_conf_t *cfg;

    if ((board == NULL) || (board->pwm_loop == NULL) || !diag_feat_can_wait())
    {
        return 0;
    }
    cfg = board->pwm_loop;
    if ((cfg->master_ch == cfg->slave_ch) || (cfg->freq_hz == 0) || (cfg->src_clk_hz <= cfg->freq_hz) ||
        (cfg->tol_ppm == 0))
    {
        return 0;
    }
    /* 芯片层是否真的提供了三个必需寄存器：按“取不到地址”判定，与手册核对状态联动。 */
    {
        pwm_regs_t s;
        if ((pwm_fetch(cfg->slave_ch, &s) == 0) || (pwm_fetch(cfg->master_ch, &s) == 0))
        {
            return 0;
        }
    }
    return 1;
}

/*
 * 功能执行入口：只允许上电阶段运行（会改写并恢复 PWM 寄存器）。
 * 运行阶段直接返回 0 视为“不执行”；前提不足返回 0（禁用不等同故障）；
 * 测量超差返回 ERR_PWM_FUNC，并在日志中输出实测计数、期望与 ppm。
 */
int diag_feat_pwm_exec(uint64_t arg, diag_phase_t phase)
{
    const diag_board_conf_t *board = diag_board();
    uint64_t                counts = 0, elapsed = 0;
    int                     r;

    (void)arg;
    if ((phase != DIAG_PHASE_BOOT) || (board == NULL) || (board->pwm_loop == NULL))
    {
        return 0;
    }
    r = pwm_measure(board->pwm_loop, &counts, &elapsed);
    if (r < 0)
    {
        return 0; /* 前提不成立：禁用 */
    }
    s_pwm_last_counts = counts;
    return (r > 0) ? ERR_PWM_FUNC : 0;
}

/* 供主机自检核对：最近一次环回实测到的周期锁存值（时钟数，正常应接近 src_clk_hz/freq_hz）。 */
uint64_t diag_feat_pwm_counts(void)
{
    return s_pwm_last_counts;
}
