/**************************************************************************************************
 * Filename:   sim_pwm.c
 * Purpose:    PWM 时钟环回的行为模型（主机模拟）：
 *             master 通道按 full_buffer 设定的周期输出方波，slave 通道在 cap_ctrl 使能期间
 *             对上升沿计数，停表时把窗内计数定格到 in_count。
 *             计数按"虚拟时基差 × 实测频率"懒计算，因此库里的门控时序（先起算再使能、
 *             先停表再读取）都会被真实反映出来，而不是永远读到一个固定值。
 *
 *             SIM_FAULT_PWM_DRIFT：把 master 实际输出频率抬高 10%，
 *             用于证明功能诊断真的会报频偏超差，而不是只证明它能跑完。
 *
 *             模型假定 PWM 输入时钟 100MHz（LS2K1500 南桥典型值），
 *             与板级配置 diag_pwm_loop_conf_t.src_clk_hz 必须一致，否则频偏判定会失准——
 *             这一点在板级配置注释里同样写明，上板前需随时钟树核对。
 **************************************************************************************************/

#include <stddef.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

#define SIM_PWM_SRC_CLK (100000000u) /* 模型侧的 PWM 输入时钟，与板级 src_clk_hz 对齐 */

#define SIM_PWM_CTRL_ENABLE (0x001u)
#define SIM_CAP_ENABLE      (0x01u)
#define SIM_CAP_RESET       (0x02u)

typedef struct
{
    uint64_t m_ctrl;  /* master 输出使能寄存器 */
    uint64_t m_full;  /* master 周期（输入时钟计数） */
    uint64_t i_count; /* slave 输入计数寄存器 */
    uint64_t c_ctrl;  /* slave 计数控制寄存器 */
    uint64_t arm_us;  /* 计数窗起点 */
    uint64_t latch;   /* 停表定格的计数值 */
    uint8_t  armed;
} sim_pwm_t;

static sim_pwm_t g_pwm; /* 一份即可：板级只描述一对环回通道 */

/* master 当前的实际输出频率（Hz） */
static uint64_t sim_pwm_freq(const sim_pwm_t *p)
{
    uint64_t period = diag_sim_cell_read(p->m_full, 4) & 0xFFFFFFFFu;
    uint64_t freq;

    if (period < 2u)
    {
        return 0; /* 周期配得不合法：没有时钟输出 */
    }
    freq = (uint64_t)SIM_PWM_SRC_CLK / period;
    if ((diag_sim_faulted() & SIM_FAULT_PWM_DRIFT) != 0)
    {
        freq += freq / 10u; /* 晶振/时钟树偏差 10%，远超容差 */
    }
    return freq;
}

static uint64_t sim_pwm_read_count(uint64_t addr, uint32_t width, void *ctx)
{
    sim_pwm_t *p = (sim_pwm_t *)ctx;

    (void)addr;
    (void)width;
    return p->latch & 0xFFFFFFFFu;
}

static void sim_pwm_write_count(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_pwm_t *p = (sim_pwm_t *)ctx;

    (void)addr;
    (void)width;
    (void)val;
    p->latch = 0; /* 写 in_count = 清零起算点，与硬件一致 */
}

static uint64_t sim_pwm_read_cap(uint64_t addr, uint32_t width, void *ctx)
{
    sim_pwm_t *p = (sim_pwm_t *)ctx;
    uint64_t    v = 0;

    (void)addr;
    (void)width;
    if (p->armed)
    {
        v |= SIM_CAP_ENABLE;
    }
    return v;
}

static void sim_pwm_write_cap(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_pwm_t *p      = (sim_pwm_t *)ctx;
    int        enable = ((val & SIM_CAP_ENABLE) != 0) ? 1 : 0;
    uint64_t   now    = diag_sim_now();

    (void)addr;
    (void)width;
    if ((val & SIM_CAP_RESET) != 0)
    {
        p->latch = 0; /* 清零重新起算 */
    }
    if (enable && !p->armed)
    {
        /* 此刻的虚拟时基就是库随后取到的 t0（访问计费已在挂回调之前完成） */
        p->armed   = 1;
        p->arm_us  = now;
    }
    else if (!enable && p->armed)
    {
        uint64_t elapsed = (now >= p->arm_us) ? (now - p->arm_us) : 0;
        uint64_t freq    = sim_pwm_freq(p);

        /* 计数只在 master 真正输出方波时累加：先停表再恢复 master 的写法会少算，
           但库是"先停 slave 计数、后恢复 master"，顺序正确，这里如实反映 */
        if ((diag_sim_cell_read(p->m_ctrl, 4) & SIM_PWM_CTRL_ENABLE) == 0)
        {
            freq = 0;
        }
        p->latch = (freq * elapsed) / 1000000u;
        p->armed = 0;
    }
}

void sim_pwm_attach(const diag_board_conf_t *board)
{
    const diag_pwm_loop_conf_t *cfg;
    uint8_t                     slave;

    if ((board == NULL) || (board->pwm_loop == NULL))
    {
        return;
    }
    cfg   = board->pwm_loop;
    /* 模型确实仿真了输入计数能力：向芯片层表认领这两条寄存器（真实板卡须先与手册核对） */
    (void)diag_reg_confirm("pwm", "in_count");
    (void)diag_reg_confirm("pwm", "cap_ctrl");

    g_pwm.m_ctrl  = diag_reg_addr("pwm", cfg->master_ch, "ctrl", NULL, NULL);
    g_pwm.m_full  = diag_reg_addr("pwm", cfg->master_ch, "full_buffer", NULL, NULL);
    slave         = cfg->slave_ch;
    g_pwm.i_count = diag_reg_addr("pwm", slave, "in_count", NULL, NULL);
    g_pwm.c_ctrl  = diag_reg_addr("pwm", slave, "cap_ctrl", NULL, NULL);
    if ((g_pwm.m_ctrl == 0) || (g_pwm.m_full == 0) || (g_pwm.i_count == 0) || (g_pwm.c_ctrl == 0))
    {
        return; /* 前提不成立：不挂模型，功能诊断会把自己记为缺失 */
    }
    g_pwm.arm_us  = 0;
    g_pwm.latch   = 0;
    g_pwm.armed   = 0;
    diag_sim_attach(g_pwm.i_count, sim_pwm_read_count, sim_pwm_write_count, &g_pwm);
    diag_sim_attach(g_pwm.c_ctrl, sim_pwm_read_cap, sim_pwm_write_cap, &g_pwm);
}

void sim_pwm_reset(void)
{
    g_pwm.arm_us     = 0;
    g_pwm.latch      = 0;
    g_pwm.armed      = 0;
}
