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
 *
 *             寄存器交互流程（对应功能诊断的四步）：
 *               1) 诊断先写 master 的 ctrl/full_buffer 启动输出；
 *               2) 清 slave 的 in_count 并写 cap_ctrl 的使能位，模型记录当前虚拟时间
 *                  作为计数窗口起点；
 *               3) 诊断等待一个门控时间后写 cap_ctrl 关闭使能，模型用“停止时刻 - 起点”
 *                  乘以当前 master 实际频率，算出窗口内脉冲数并锁存到 in_count；
 *               4) 诊断读 in_count，与“期望频率 × 窗口时间”比较，偏差超过容差就报错。
 *
 *             为什么计数按“虚拟时间差”懒计算：
 *               主机没有真实硬件递增计数器，若每次读都返回固定值，诊断就只能验证流程
 *               跑通而无法验证频偏判断。按虚拟时间差计算后，窗口长度、使能顺序、
 *               master 是否真的打开都会影响结果，测试才真正覆盖门控时序。
 *
 *             限制：模型只模拟一对环回通道（板级只描述一对），且假定输入时钟固定
 *             100MHz；如果板级配置的 src_clk_hz 不同，模型须同步修改 SIM_PWM_SRC_CLK，
 *             否则“实际频率”与“期望频率”使用不同基准，健康板卡也会被判超差。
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

#define SIM_PWM_CTRL_ENABLE (0x001u)
#define SIM_CAP_ENABLE      (0x01u)
#define SIM_CAP_RESET       (0x02u)

/*
 * 一对环回通道的状态：
 *   - m_ctrl/m_full 指向 master 的控制和周期寄存器；
 *   - i_count/c_ctrl 指向 slave 的输入计数和捕获控制寄存器；
 *   - arm_us 是计数窗口起点，latch 是停表时锁存的计数值，armed 表示计数窗口是否打开。
 * 只用一份全局结构，因为一块板卡的功能诊断只描述一对环回通道；多对需求需扩展为数组。
 */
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

/*
 * 根据 master 的 full_buffer（一个周期包含的输入时钟数）计算实际输出频率：
 *   freq = 输入时钟 / 周期。
 * 周期小于 2 视为非法配置，返回 0 表示没有方波输出；
 * 若注入 PWM_DRIFT 故障，则在正常频率上增加 10%，用于触发诊断的超差判定。
 */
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

/* 读 slave 输入计数：返回上一次停表锁存的计数值（低 32 位）。 */
static uint64_t sim_pwm_read_count(uint64_t addr, uint32_t width, void *ctx)
{
    sim_pwm_t *p = (sim_pwm_t *)ctx;

    (void)addr;
    (void)width;
    return p->latch & 0xFFFFFFFFu;
}

/* 写 slave 输入计数：硬件上该操作把计数清零并重新起算，这里同步清空锁存值。 */
static void sim_pwm_write_count(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_pwm_t *p = (sim_pwm_t *)ctx;

    (void)addr;
    (void)width;
    (void)val;
    p->latch = 0; /* 写 in_count = 清零起算点，与硬件一致 */
}

/* 读捕获控制：返回当前 ENABLE 位状态，用于确认诊断写的使能/关闭命令生效。 */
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

/*
 * 写捕获控制（slave）：
 *   - 写入 RESET 位：清空锁存计数；
 *   - 从关闭变为打开（ENABLE 0->1）：记录当前虚拟时间为窗口起点；
 *   - 从打开变为关闭（1->0）：计算经过的微秒数，乘以 master 实际频率，除以 1e6
 *     得到窗口内脉冲数并锁存；若此时 master 未被使能，频率按 0 计（不产生脉冲）。
 * 这里严格按“先停表再读计数”的时序计算，能暴露诊断里使能/停表顺序写反的问题。
 */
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

/*
 * 按板级配置挂载 PWM 环回模型：
 *   前提是 board->pwm_loop 非空；挂载时先向寄存器表认领 in_count/cap_ctrl
 *   （这两项在芯片层表里原为待确认，模型确实实现了它们，所以认领后功能项生效）。
 *   然后按 master/slave 通道号查询四个寄存器地址，全部找到才挂回调；
 *   任一地址查不到就返回，功能诊断会按前提不满足自动禁用，不当作故障。
 */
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

/* 清空计数窗口与锁存值；寄存器地址由下一次 attach 重新填写。 */
void sim_pwm_reset(void)
{
    g_pwm.arm_us     = 0;
    g_pwm.latch      = 0;
    g_pwm.armed      = 0;
}
