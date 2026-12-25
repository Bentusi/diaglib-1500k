/**************************************************************************************************
 * Filename:   sim_pwm.c
 * Purpose:    PWM 时钟环回的行为模型（主机模拟），按《龙芯2K1500处理器用户手册 V1.0》
 *             §17.3/§17.4.2 建模：master 通道按 full_buffer 输出方波；slave 通道把
 *             CTRL 写成 EN|CAPTE 即进入脉冲测量模式，此后读 slave 的 full_buffer
 *             返回“最近一个完整输入周期的时钟数”（按 master 当前配置现算）。
 *             不再有 in_count/cap_ctrl 寄存器——那两条是旧工程臆想偏移，已随手册核对删除。
 *
 *             SIM_FAULT_PWM_DRIFT：把 master 实际输出频率抬高 10%，即锁存的周期数
 *             缩短 1/1.1，用于证明功能诊断真的会报频偏超差，而不是只证明它能跑完。
 *
 *             模型假定 PWM 输入时钟 100MHz（LS2K1500 南桥典型值），
 *             与板级配置 diag_pwm_loop_conf_t.src_clk_hz 必须一致，否则频偏判定会失准。
 *
 *             寄存器交互流程（对应功能诊断的测量步骤）：
 *               1) 诊断写 master 的 full/low 定周期，再写 ctrl=EN 启动输出；
 *               2) 诊断写 slave 的 ctrl=EN|CAPTE 进入测量模式；
 *               3) 门控等待后诊断读 slave 的 full_buffer：模型此刻按 master 的
 *                  周期与故障位算出“实测周期计数”返回；
 *               4) 诊断把 slave ctrl 恢复原值（退出测量），读写行为回归普通单元。
 *             只有写入值恰好为 EN|CAPTE（低 11 位 == 0x101）才进入测量模式：
 *             寄存器级诊断的写模板（0x55555555/0xAAAAAAAA 低 11 位分别是 0x155/0x0AA）
 *             不会误触发，两套诊断互不干扰。
 *
 *             限制：模型只模拟一对环回通道（板级只描述一对），且假定输入时钟固定
 *             100MHz；板级配置的 src_clk_hz 不同时，须同步修改 SIM_PWM_SRC_CLK。
 **************************************************************************************************/

#include <stddef.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

/*
 * 模型侧输入时钟：必须与板级配置 src_clk_hz 一致。这里用宏而不是读配置，
 * 是为了让模型输出频率在测试里稳定可预期；板级配置改变时必须同步改此宏。
 */
#define SIM_PWM_SRC_CLK (100000000u) /* 模型侧的 PWM 输入时钟，与板级 src_clk_hz 对齐 */

#define SIM_PWM_CTRL_ENABLE (0x001u) /* 手册 §17.3 bit0=EN */
#define SIM_PWM_CTRL_CAPTE  (0x100u) /* 手册 §17.3 bit8=CAPTE（脉冲测量使能） */
#define SIM_PWM_MEAS_PATTERN                                                                                         \
    (SIM_PWM_CTRL_ENABLE | SIM_PWM_CTRL_CAPTE) /* 测量模式的低 11 位签名，避免被写模板误触发 */

/*
 * 一对环回通道的状态：
 *   - m_ctrl/m_full 指向 master 的控制和周期寄存器（走普通单元存储）；
 *   - s_ctrl/s_full 指向 slave 的测量控制与周期锁存寄存器（挂本模型回调）；
 *   - ctrl_shadow/full_shadow 保存 slave 两个寄存器的“普通写入值”，
 *     非测量模式下按普通寄存器语义原样回读，保证寄存器级写模板回读测试不受影响；
 *   - armed 表示当前处于 CAPTE 测量模式。
 * 只用一份全局结构，因为一块板卡的功能诊断只描述一对环回通道；多对需求需扩展为数组。
 */
typedef struct
{
    uint64_t m_ctrl;      /* master 输出使能寄存器 */
    uint64_t m_full;      /* master 周期（输入时钟计数） */
    uint64_t s_ctrl;      /* slave 控制寄存器地址 */
    uint64_t s_full;      /* slave 周期锁存寄存器地址 */
    uint64_t ctrl_shadow; /* slave ctrl 的普通存储影子 */
    uint64_t full_shadow; /* slave full 的普通存储影子 */
    uint8_t  armed;       /* 测量模式开关 */
} sim_pwm_t;

static sim_pwm_t g_pwm; /* 一份即可：板级只描述一对环回通道 */

/*
 * 当前“实测周期计数”：master full_buffer 即输出周期（输入时钟数）。
 * 周期小于 2 或 master 未使能时返回 0，表示没有方波可测；
 * 注入 PWM_DRIFT 故障时实际频率 +10%，周期相应缩短为 10/11。
 */
static uint64_t sim_pwm_meas_ticks(const sim_pwm_t *p)
{
    uint64_t period;

    (void)p;
    period = diag_sim_cell_read(g_pwm.m_full, 4) & 0xFFFFFFFFu;
    if ((period < 2u) || ((diag_sim_cell_read(g_pwm.m_ctrl, 4) & SIM_PWM_CTRL_ENABLE) == 0u))
    {
        return 0u;
    }
    if ((diag_sim_faulted() & SIM_FAULT_PWM_DRIFT) != 0u)
    {
        period = (period * 10u) / 11u; /* 频率高 10% ⇒ 周期短 1/11 */
    }
    return period;
}

/* slave CTRL：读回影子值；写入恰好 EN|CAPTE 进入测量模式，其余值退出并正常存储。 */
static uint64_t sim_pwm_read_ctrl(uint64_t addr, uint32_t width, void *ctx)
{
    sim_pwm_t *p = (sim_pwm_t *)ctx;

    (void)addr;
    (void)width;
    return p->ctrl_shadow & 0xFFFFFFFFu;
}

static void sim_pwm_write_ctrl(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_pwm_t *p = (sim_pwm_t *)ctx;

    (void)addr;
    (void)width;
    p->ctrl_shadow = val & 0xFFFFFFFFu;
    p->armed       = ((val & 0x7FFu) == SIM_PWM_MEAS_PATTERN) ? 1u : 0u;
}

/* slave FULL_BUFFER：测量模式中返回实测周期；非测量模式表现为普通可写寄存器。 */
static uint64_t sim_pwm_read_full(uint64_t addr, uint32_t width, void *ctx)
{
    sim_pwm_t *p = (sim_pwm_t *)ctx;

    (void)addr;
    (void)width;
    if (p->armed)
    {
        return sim_pwm_meas_ticks(p);
    }
    return p->full_shadow & 0xFFFFFFFFu;
}

static void sim_pwm_write_full(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_pwm_t *p = (sim_pwm_t *)ctx;

    (void)addr;
    (void)width;
    p->full_shadow = val & 0xFFFFFFFFu;
}

/*
 * 按板级配置挂载 PWM 环回模型：
 *   前提是 board->pwm_loop 非空；按 master/slave 通道号查询寄存器地址，
 *   全部找到才给 slave 的 ctrl/full 挂回调；任一地址查不到就直接返回，
 *   功能诊断会按前提不满足自动禁用，不当作故障。
 */
void sim_pwm_attach(const diag_board_conf_t *board)
{
    const diag_pwm_loop_conf_t *cfg;

    if ((board == NULL) || (board->pwm_loop == NULL))
    {
        return;
    }
    cfg        = board->pwm_loop;
    g_pwm.m_ctrl = diag_reg_addr("pwm", cfg->master_ch, "ctrl", NULL, NULL);
    g_pwm.m_full = diag_reg_addr("pwm", cfg->master_ch, "full_buffer", NULL, NULL);
    g_pwm.s_ctrl = diag_reg_addr("pwm", cfg->slave_ch, "ctrl", NULL, NULL);
    g_pwm.s_full = diag_reg_addr("pwm", cfg->slave_ch, "full_buffer", NULL, NULL);
    if ((g_pwm.m_ctrl == 0) || (g_pwm.m_full == 0) || (g_pwm.s_ctrl == 0) || (g_pwm.s_full == 0))
    {
        return; /* 前提不成立：不挂模型，功能诊断会把自己记为缺失 */
    }
    g_pwm.ctrl_shadow = 0;
    g_pwm.full_shadow = 0;
    g_pwm.armed       = 0;
    diag_sim_attach(g_pwm.s_ctrl, sim_pwm_read_ctrl, sim_pwm_write_ctrl, &g_pwm);
    diag_sim_attach(g_pwm.s_full, sim_pwm_read_full, sim_pwm_write_full, &g_pwm);
}

/* 退出测量模式并清影子；寄存器地址由下一次 attach 重新填写。 */
void sim_pwm_reset(void)
{
    g_pwm.ctrl_shadow = 0;
    g_pwm.full_shadow = 0;
    g_pwm.armed       = 0;
}
