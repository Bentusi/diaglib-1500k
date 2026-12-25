/****************************************************************################################**
 * Filename:   diag_pwm.c
 * Purpose:    LS2K1500 PWM 控制器（6 通道）寄存器诊断。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

#define PWM_CHANNEL_MAX      (6)

/* pwm寄存器描述（偏移与位定义已按《龙芯2K1500处理器用户手册 V1.0》§17 核对）
 * CYCLE_READ 只标 ctrl（使能与模式配置）：low_buffer/full_buffer 是周期与占空比较值，
 * 业务调整波形时会变；若某板卡确认运行期不改波形，可再放开这两条。
 *
 * 手册 §17.3：通道内只有 Low_buffer(+0x4)/Full_buffer(+0x8)/CTRL(+0xC) 三个寄存器；
 * CTRL 位序 bit0=EN、bit3=OE、bit4=SINGLE、bit5=INTE、bit6=INT（读=中断状态、写1=清中断）、
 * bit7=RST、bit8=CAPTE（脉冲测量使能）、bit9=INVERT、bit10=DZONE。
 * ctrl 比较掩码 0x7B9 排除 bit6：它是中断状态/清除位，回读值随总线活动变化，不能当静态基准。
 *
 * 脉冲测量能力（供"时钟环回"功能诊断使用）不是独立计数器寄存器：
 * §17.4.2 规定把 CTRL.CAPTE 置 1 后，硬件把每个完整输入周期的时钟数锁存进
 * full_buffer（low_buffer 锁存低电平段）。早期工程预留的 in_count/cap_ctrl 两条
 * （通道内 0x20/0x24）在 2K1500 上不存在，已随手册核对删除——不要再按名字取用。 */
static reg_t pwm_reg[] = {
    {"low_buffer", 0x00000000, 0x0004, 0x00000000ffffffff, 32, READ_WRITE, 0},
    {"full_buffer", 0x00000000, 0x0008, 0x00000000ffffffff, 32, READ_WRITE, 0},
    {"ctrl", 0x00000000, 0x000c, 0x00000000000007b9, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0}, /* bit6=INT 状态位不参与比较（手册 §17.3） */
};
#define PWM_REG_SIZE (sizeof(pwm_reg) / sizeof(pwm_reg[ 0 ]))

static uint64_t pwm_base(uint64_t ch)
{
    if (ch >= PWM_CHANNEL_MAX)
        return 0;
    return (uint64_t)(PCI_ADDR(2, 0) + 0x20000ULL + (ch << 8));
}

int diag_pwm_reg(uint64_t ch, diag_phase_t phase)
{
    uint64_t base = pwm_base(ch);
    if (base == 0)
    {
        return ERR_DIAG_RANGE;
    }
    return diag_map_reg_err(peripheral_diag(base, pwm_reg, PWM_REG_SIZE, phase), ERR_PWM_REG_INIT_VAL, ERR_PWM_REG_WR);
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_pwm = GRP("pwm", PWM_CHANNEL_MAX, pwm_base, pwm_reg, PWM_REG_SIZE);
