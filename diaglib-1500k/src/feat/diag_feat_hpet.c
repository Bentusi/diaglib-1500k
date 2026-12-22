/**************************************************************************************************
 * Filename:   diag_feat_hpet.c
 * Purpose:    定时精度功能诊断：把 HPET 主计数器的走数与移植层时基 now_us() 做滚动比对，
 *             换算成 ppm 与容差比较。验证"芯片计数器在数、且频率对得上"，
 *             这是寄存器级 HPET 自检（只读比对能力/配置寄存器）证明不了的那一半。
 *             对应进度报告"HPET/定时 60%"里缺的功能部分。
 *
 *             对硬件/系统的设计要求（缺任一条该项从清单里跳过，记为缺失）：
 *               1) HPET 主计数器在上电后必须持续计数：复位后 general_config.EN=1，
 *                  且诊断期间没有任何软件停表。本库全程只读，绝不写 HPET 任何寄存器
 *                  （不 stop 计数器、不改 comparator，避免打断业务定时）。
 *               2) 主计数器频率 cnt_hz 必须由板级时钟树确认后填入 diag_hpet_cmp_conf_t：
 *                  LS2K1500 南桥 HPET 通常为 100MHz，填错会把"定时正常"判成"超差"。
 *                  若手册给出的能力寄存器 CounterClockPeriod 与该值不一致，以板级时钟树为准。
 *               3) 移植层 now_us() 必须单调且与时基真实流逝时间一致：
 *                  本诊断是"两个时钟互相核对"，它发现的是二者之一异常，无法指出是哪一个；
 *                  因此 CPU 时钟那一路另有 PWM 环回诊断（diag_feat_pwm.c）做交叉印证。
 *               4) 计数器位宽按芯片层表里 main_counter 的 mask 处理（LS2K1500 为 32-bit），
 *                  回绕在掩码内自然成立，不需要额外的回绕补偿代码。
 *
 *             运行期约束（重要）：本项是纯只读项、RUN 阶段执行，
 *             所以判定窗口取"上一次访问到这一次访问的自然间隔"，
 *             绝不在时间片里忙等凑窗口——那会把 window_us 预算直接吃掉。
 *             间隔不足 window_us 时本次跳过（不判定、不报错），等下一次自然到期再比。
 * 合同需求:   R10.2 HPET 定时功能自检（主计数器增量 vs 移植层时基增量，滚动比 ppm；库不写 HPET）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_io.h"
#include "diaglib/diag_internal.h"
#include "diaglib/errno_diag.h"

static uint64_t s_hpet_cnt_addr; /* 已解析的主计数器地址，0=未解析 */
static uint64_t s_hpet_cnt_mask; /* 表里的有效位，兼作回绕掩码 */
static uint32_t s_hpet_cnt_w;
static uint64_t s_last_counter;
static uint64_t s_last_now_us;
static uint64_t s_hpet_last_ppm; /* 最近一次实测偏差，供日志与主机自检核对 */

static int hpet_resolve(void)
{
    s_hpet_cnt_addr = diag_reg_addr("hpet", 0, "main_counter", &s_hpet_cnt_w, &s_hpet_cnt_mask);
    return (s_hpet_cnt_addr != 0) ? 1 : 0;
}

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

    counter = hpet_counter();
    now     = diag_now_us();

    /* BOOT 首轮（或本项第一次被调用）只立基准，不判定 */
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
        /* 自然间隔还没到判定窗口：本次不判定，也绝不忙等补齐 */
        return 0;
    }

    /* 回绕在表给出的掩码内自然成立：先减再按掩码取模 */
    d_cnt = (counter - s_last_counter) & s_hpet_cnt_mask;
    if (d_cnt == 0ULL)
    {
        DIAG_LOG("diag: hpet main counter not advancing: now_us=%lu window=%lu\r\n", (unsigned long)now,
                 (unsigned long)d_us);
        s_last_counter = counter;
        s_last_now_us  = now;
        return ERR_HPET_FUNC; /* 时基在走、计数器不动：HPET 停表或频率为 0 */
    }

    expected          = (cfg->cnt_hz * d_us) / 1000000u;
    s_last_counter    = counter;
    s_last_now_us     = now;
    if (expected == 0ULL)
    {
        return 0; /* 窗口太短，量化误差会盖过真实偏差：本次不判定 */
    }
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
    (void)phase;
    return 0;
}

/* 供主机自检核对：最近一次 HPET 与移植层时基的偏差（ppm） */
uint64_t diag_feat_hpet_ppm(void)
{
    return s_hpet_last_ppm;
}

/* 复位滚动基准：上电全诊断开始前由调度器调用，避免拿跨阶段的间隔来判定 */
void diag_feat_hpet_reset(void)
{
    s_last_counter = 0;
    s_last_now_us  = 0;
    s_hpet_last_ppm = 0;
}
