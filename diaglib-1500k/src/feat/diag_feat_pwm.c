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
 *               3) slave 侧通道必须具备"输入边沿计数 + 门控清零"能力。该能力的寄存器偏移
 *                  在 LS2K1500 手册里核对无误之前，芯片层表把 in_count/cap_ctrl 标为
 *                  UNCONFIRMED，本项自动禁用（见 src/periph/diag_pwm.c 的说明）。
 *               4) master 的输入时钟 src_clk_hz 必须随板级时钟树确认填入配置：
 *                  频偏判定以它折算分频值，填错会把"时钟正常"判成"超差"。
 *               5) 门控时间 gate_us 必须 ≤ 单次时间片预算，且移植层须提供 delay_us；
 *                  整个测量在上电阶段的临界区内完成，中断延迟上限因此等于 gate_us。
 *                  —— 若主控对中断延迟敏感，应把 gate_us 调小到 200us 量级并相应放宽容差。
 *               6) 方波占空比按 50% 输出，slave 计的是上升沿，故预计计数 = freq_hz × gate_us。
 *               7) tol_ppm 必须大于本项的量化下限：实测计数只有 ±1 的分辨率，
 *                  1 个计数就折合 1e6/(freq_hz × gate_us / 1e6) ppm；门控窗本身还受移植层
 *                  时基分辨率限制，再加一个时基量子的误差。
 *                  例：1MHz 方波 + 1ms 门控 → 预计 1000 计数，量化下限约 1000ppm，
 *                  容差至少要取几千 ppm（本库演示取 20000ppm）。
 *                  要收严容差只能提高 freq_hz 或拉长 gate_us（后者会等比放大临界区长度），
 *                  把 tol_ppm 直接填到量化下限以下会得到恒定的"超差"误报。
 *
 *             判定式：|实测 - 预计| × 1e6 / 预计 > tol_ppm → ERR_PWM_FUNC。
 *             预计计数过小时量化误差会盖过真实频偏，故要求 freq_hz × gate_us ≥ 1000 个计数，
 *             不满足时本项按"配置不足"禁用并给出日志，而不是给一个不可信的通过。
 * 合同需求:   R1.1 时钟诊断通过时钟环回检测实现、R1.2 一路 PWM 输出方波 + 另一路接收环回（2K1500 无内部环回位，环回靠板级直连走线）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_io.h"
#include "diaglib/diag_internal.h"
#include "diaglib/errno_diag.h"

/* PWM ctrl 位定义 [待手册核对]：bit0 使能，bit[3:1]/bit[7:4] 为分频与模式位。
   本诊断的做法是"清掉除使能外的所有位"，即按最裸的一次计数输出，避免依赖具体分频位序。 */
#define PWM_CTRL_ENABLE  (0x001u)
#define PWM_CTRL_KEEP    (0x7f9u) /* 表内 ctrl 的比较位，恢复时只写回这些位 */

#define PWM_MIN_COUNTS   (1000u) /* 量化误差可忽略所需的最小预计计数 */
#define PWM_CAP_ENABLE   (0x01u) /* cap_ctrl：使能输入计数 */
#define PWM_CAP_RESET    (0x02u) /* cap_ctrl：清零并重新起算 */

static uint64_t s_pwm_last_counts; /* 最近一次实测计数，供日志与主机自检核对 */

/*
 * 一个 PWM 通道需要访问的寄存器地址集合：控制、周期、低电平占比，以及从机侧
 * 输入计数和捕获控制。所有地址都通过“组名 + 寄存器名”从芯片层描述表解析，
 * 本文件不写死任何偏移，换芯片时只换寄存器表。
 */
typedef struct
{
    uint64_t ctrl;
    uint64_t full;
    uint64_t low;
    uint64_t in_count;
    uint64_t cap_ctrl;
} pwm_regs_t;

/*
 * 解析指定通道的寄存器地址。need_input=1 时额外要求输入计数寄存器可用
 * （slave 通道）；任一必需地址缺失返回 0，表示该芯片/板级前提不成立，
 * 调用方应把本项禁用而不是报硬件故障。
 */
static int pwm_fetch(uint64_t ch, pwm_regs_t *r, int need_input)
{
    /* 按名字取地址；未与手册核对或表里没有的项会返回 0。 */
    r->ctrl     = diag_reg_addr("pwm", ch, "ctrl", NULL, NULL);
    r->full     = diag_reg_addr("pwm", ch, "full_buffer", NULL, NULL);
    r->low      = diag_reg_addr("pwm", ch, "low_buffer", NULL, NULL);
    r->in_count = diag_reg_addr("pwm", ch, "in_count", NULL, NULL);
    r->cap_ctrl = diag_reg_addr("pwm", ch, "cap_ctrl", NULL, NULL);
    if ((r->ctrl == 0) || (r->full == 0) || (r->low == 0))
    {
        return 0;
    }
    if (need_input && ((r->in_count == 0) || (r->cap_ctrl == 0)))
    {
        return 0;
    }
    return 1;
}

/*
 * 环回测量核心：master 输出方波，slave 在门控窗口内统计上升沿数量。
 * 步骤与原因：
 *   1) 设置 master 周期寄存器为“输入时钟 / 期望频率”，低电平为半周期（50% 占空）；
 *   2) 先清 slave 输入计数并复位捕获控制，再开 master 输出与 slave 计数，
 *      保证计数窗口从同一个起点开始，不会带入上一轮残留；
 *   3) 用移植层延时等待 gate_us，再记录实际经过的微秒数；
 *   4) 用实际经过时间折算预计计数并计算 ppm 偏差，与板级容差比较；
 *   5) 无论测量成功、失败还是提前退出，都要按备份恢复所有改动过的寄存器。
 * 返回值：0 通过，1 频率超差，-1 前提不足（禁用，不报错）。
 */
static int pwm_measure(const diag_pwm_loop_conf_t *cfg, uint64_t *counts, uint64_t *elapsed_us)
{
    pwm_regs_t m, s;
    uint64_t   t0, t1, expected, diff, ppm;

    if ((pwm_fetch(cfg->master_ch, &m, 0) == 0) || (pwm_fetch(cfg->slave_ch, &s, 1) == 0))
    {
        DIAG_LOG("diag: pwm loopback disabled, chip table lacks ctrl/full/low/in_count/cap_ctrl\r\n");
        return -1; /* 前提不成立：按禁用处理，不报错 */
    }

    /*
     * 备份将要改写的寄存器原值：master 的 ctrl/full/low 与 slave 的 ctrl/cap_ctrl。
     * 任何返回路径（包括中途参数不足）都要保证把原配置写回去，避免影响业务 PWM。
     */
    {
        uint64_t m_ctrl = readl(m.ctrl), m_full = readl(m.full), m_low = readl(m.low);
        uint64_t s_ctrl = readl(s.ctrl), s_cap = readl(s.cap_ctrl);
        uint64_t gate   = (cfg->gate_us != 0) ? cfg->gate_us : DIAG_PWM_LOOP_DEF_GATE_US;
        uint64_t period = (uint64_t)cfg->src_clk_hz / (uint64_t)cfg->freq_hz; /* 输出周期计数 */

        /* 输入时钟必须至少能分出 2 个计数周期，否则无法产生 50% 占空方波。 */
        if (period < 2u)
        {
            DIAG_LOG("diag: pwm loopback disabled, src_clk %uHz cannot divide to %uHz\r\n", cfg->src_clk_hz,
                     cfg->freq_hz);
            return -1;
        }
        /* 配置波形：full 决定总周期，low 决定低电平长度；随后复位并启动 slave 计数。 */
        writel(period, m.full);
        writel(period / 2u, m.low);
        writel(0u, s.in_count);
        writel(s_cap | PWM_CAP_RESET, s.cap_ctrl);
        writel(PWM_CTRL_ENABLE, m.ctrl); /* 清掉分频/模式位，只留使能 */
        writel(PWM_CAP_ENABLE, s.cap_ctrl);

        /* 记录门控窗口的实际起止时间：后续用实测 elapsed_us 而非名义 gate 折算期望值。 */
        t0 = diag_now_us();
        (void)diag_feat_wait_us((uint32_t)gate);
        t1 = diag_now_us();

        /* 先停 slave 计数并读取结果，再按备份恢复现场；读取放在恢复前避免计数被清掉。 */
        writel(0u, s.cap_ctrl); /* 先停计数 */
        writel(s_ctrl, m.ctrl); /* 再恢复 master 原配置 */
        *counts     = readl(s.in_count);
        *elapsed_us = t1 - t0;

        writel(m_ctrl, m.ctrl);
        writel(m_full, m.full);
        writel(m_low, m.low);
        writel(s_cap, s.cap_ctrl);
    }

    /*
     * 以实测经过的时间为准折算预计计数：移植层时钟与延时都可能略有出入，
     * 用实际窗口比用名义 gate_us 更不容易把调度抖动误判成时钟故障。
     * 期望计数太小（<1000）时 ±1 计数量化误差就会超过可接受范围，此时跳过判定。
     */
    expected = ((uint64_t)cfg->freq_hz * *elapsed_us) / 1000000u;
    if (expected < PWM_MIN_COUNTS)
    {
        DIAG_LOG("diag: pwm loopback skipped, gate too short (expected=%lu counts)\r\n", (unsigned long)expected);
        return -1;
    }
    /* 计算相对偏差 ppm（百万分之一）：偏差绝对值 / 期望值 × 1e6。 */
    diff = (*counts > expected) ? (*counts - expected) : (expected - *counts);
    ppm  = (diff * 1000000u) / expected;
    if (ppm > (uint64_t)cfg->tol_ppm)
    {
        DIAG_LOG("diag: pwm loopback freq out of tolerance: counts=%lu exp=%lu ppm=%lu tol=%u\r\n",
                 (unsigned long)*counts, (unsigned long)expected, (unsigned long)ppm, cfg->tol_ppm);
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
    /* 芯片层是否真的提供了输入计数寄存器：按“取不到地址”判定，与手册核对状态联动。 */
    {
        pwm_regs_t s;
        if ((pwm_fetch(cfg->slave_ch, &s, 1) == 0) || (pwm_fetch(cfg->master_ch, &s, 0) == 0))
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

/* 供主机自检核对：最近一次环回实测到的边沿计数（正常应接近 freq_hz × gate 时间）。 */
uint64_t diag_feat_pwm_counts(void)
{
    return s_pwm_last_counts;
}
