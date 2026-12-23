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

/* pwm寄存器描述
 * CYCLE_READ 只标 ctrl（使能与分频配置）：low_buffer/full_buffer 是周期与占空比较值，
 * 业务调整波形时会变；若某板卡确认运行期不改波形，可再放开这两条。
 *
 * in_count / cap_ctrl 是给"时钟环回"功能诊断用的输入计数寄存器：
 *   [待手册核对] LS2K1500 手册 PWM 章节确认通道内是否存在输入捕获/边沿计数通道，
 *   以及其偏移与使能位。偏移暂按通道内 0x20/0x24 预留（通道间距 0x100，不与现有三项冲突），
 *   并给这两条打上 UNCONFIRMED：手册核对无误前，寄存器级诊断不读不写，
 *   功能诊断 diag_feat_pwm_loop 也自动禁用（主机模拟里由 PWM 模型"认领"后才参与）。
 *   —— 这也是对硬件设计的一条要求：要做 PWM 时钟环回，slave 侧通道必须具备输入计数能力；
 *      若该芯片没有此能力，环回应改用 GPIO 电平捕获或外部计数器，不能省掉。 */
static reg_t pwm_reg[] = {
    {"low_buffer", 0x00000000, 0x0004, 0x00000000ffffffff, 32, READ_WRITE, 0},
    {"full_buffer", 0x00000000, 0x0008, 0x00000000ffffffff, 32, READ_WRITE, 0},
    {"ctrl", 0x00000000, 0x000c, 0x00000000000007b9, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0}, /* bit6 板测写不进（疑为状态/保留位），暂移出比较 [待手册核对] */
    {"in_count", 0x00000000, 0x0020, 0x00000000ffffffff, 32, NO_NEED_DIAG | UNCONFIRMED, 0},
    {"cap_ctrl", 0x00000000, 0x0024, 0x000000000000000fu, 32, NO_NEED_DIAG | UNCONFIRMED, 0},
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
