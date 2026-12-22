/****************************************************************################################**
 * Filename:   diag_gpio.c
 * Purpose:    LS2K1500 GPIO 寄存器诊断：node 侧控制器与南桥侧控制器在同一文件里。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R11.1 GPIO 引脚功能验证（方向/数据寄存器）；复用状态由 R2.1 的配置寄存器基线覆盖，诊断中不动态改 pinmux
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

/* node上的gpio寄存器描述
 * CYCLE_READ 项：方向 oen、功能复用 func_en、中断极性/使能 —— 静态配置。
 * o（输出锁存）与 i（引脚采样）随业务与外部电平变化，不做基线比对。 */
static reg_t node_gpio_reg[] = {
    {"node_gpio_oen", 0xfffffff7, 0x0500, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"node_gpio_func_en", 0x00000000, 0x0504, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"node_gpio_o", 0x00000000, 0x0508, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"node_gpio_i", 0x00000000, 0x050c, 0x00000000ffffffff, 32, INIT_VALUE, 0},
    {"node_gpio_int_pol", 0x00000000, 0x0510, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"node_gpio_int_en", 0x00000000, 0x0514, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
};
#define NODE_GPIO_REG_SIZE (sizeof(node_gpio_reg) / sizeof(node_gpio_reg[ 0 ]))

/* 南桥上的gpio寄存器描述
 * CYCLE_READ 只标方向 oen0~7 与中断使能 int_en0~7（共 16 条，纯静态配置）。
 * o/i 是电平锁存与引脚采样，int_pol/int_edge 若业务不重配可自行放开，
 * int_clr/int_sts 为写清除与实时状态，均不比对。 */
static reg_t southbridge_gpio_reg[] = {
    {"southbridge_gpio_oen0", 0x000000f0, 0x0000, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_oen1", 0x000000ff, 0x0001, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_oen2", 0x000000ff, 0x0002, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_oen3", 0x000000ff, 0x0003, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_oen4", 0x000000ff, 0x0004, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_oen5", 0x000000ff, 0x0005, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_oen6", 0x000000ff, 0x0006, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_oen7", 0x000000ff, 0x0007, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_o0", 0x0000000f, 0x0010, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_o1", 0x00000000, 0x0011, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_o2", 0x00000000, 0x0012, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_o3", 0x00000000, 0x0013, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_o4", 0x00000000, 0x0014, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_o5", 0x00000000, 0x0015, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_o6", 0x00000000, 0x0016, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_o7", 0x00000000, 0x0017, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_i0", 0x0000000f, 0x0020, 0x00000000000000ff, 8, INIT_VALUE, 0},
    {"southbridge_gpio_i1", 0x00000000, 0x0021, 0x00000000000000ff, 8, INIT_VALUE, 0},
    {"southbridge_gpio_i2", 0x00000000, 0x0022, 0x00000000000000ff, 8, INIT_VALUE, 0},
    {"southbridge_gpio_i3", 0x00000007, 0x0023, 0x00000000000000ff, 8, INIT_VALUE, 0},
    {"southbridge_gpio_i4", 0x00000000, 0x0024, 0x00000000000000ff, 8, INIT_VALUE, 0},
    {"southbridge_gpio_i5", 0x00000000, 0x0025, 0x00000000000000ff, 8, INIT_VALUE, 0},
    {"southbridge_gpio_i6", 0x00000000, 0x0026, 0x00000000000000ff & ~(0x1), 8, INIT_VALUE, 0},
    {"southbridge_gpio_i7", 0x00000000, 0x0027, 0x00000000000000ff, 8, INIT_VALUE, 0},
    {"southbridge_gpio_int_en0", 0x00000000, 0x0030, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_int_en1", 0x00000000, 0x0031, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_int_en2", 0x00000000, 0x0032, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_int_en3", 0x00000000, 0x0033, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_int_en4", 0x00000000, 0x0034, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_int_en5", 0x00000000, 0x0035, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_int_en6", 0x00000000, 0x0036, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_int_en7", 0x00000000, 0x0037, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"southbridge_gpio_int_pol0", 0x000000ff, 0x0040, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_pol1", 0x000000ff, 0x0041, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_pol2", 0x000000ff, 0x0042, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_pol3", 0x000000ff, 0x0043, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_pol4", 0x000000ff, 0x0044, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_pol5", 0x000000ff, 0x0045, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_pol6", 0x000000ff, 0x0046, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_pol7", 0x000000ff, 0x0047, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_edge0", 0x00000000, 0x0050, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_edge1", 0x00000000, 0x0051, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_edge2", 0x00000000, 0x0052, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_edge3", 0x00000000, 0x0053, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_edge4", 0x00000000, 0x0054, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_edge5", 0x00000000, 0x0055, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_edge6", 0x00000000, 0x0056, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_edge7", 0x00000000, 0x0057, 0x00000000000000ff, 8, INIT_VALUE | READ_WRITE, 0},
    {"southbridge_gpio_int_clr0", 0x00000000, 0x0060, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_clr1", 0x00000000, 0x0061, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_clr2", 0x00000000, 0x0062, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_clr3", 0x00000000, 0x0063, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_clr4", 0x00000000, 0x0064, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_clr5", 0x00000000, 0x0065, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_clr6", 0x00000000, 0x0066, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_clr7", 0x00000000, 0x0067, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_sts0", 0x00000000, 0x0070, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_sts1", 0x00000000, 0x0071, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_sts2", 0x00000000, 0x0072, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_sts3", 0x00000000, 0x0073, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_sts4", 0x00000000, 0x0074, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_sts5", 0x00000000, 0x0075, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_sts6", 0x00000000, 0x0076, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_int_sts7", 0x00000000, 0x0077, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
};
#define SOUTHBRIDGE_GPIO_REG_SIZE (sizeof(southbridge_gpio_reg) / sizeof(southbridge_gpio_reg[ 0 ]))

static uint64_t node_gpio_base(uint64_t ch)
{
    (void)ch;
    return TO_UNCAC(0x1fe00000);
}

static uint64_t southbridge_gpio_base(uint64_t ch)
{
    (void)ch;
    return (uint64_t)(PCI_ADDR(2, 0) + 0x60000ULL);
}

int diag_node_gpio_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(node_gpio_base(ch), node_gpio_reg, NODE_GPIO_REG_SIZE, phase),
                            ERR_NODE_GPIO_REG_INIT_VAL, ERR_NODE_GPIO_REG_WR);
}

int diag_southbridge_gpio_reg(uint64_t ch, diag_phase_t phase)
{
    uint64_t base = southbridge_gpio_base(ch);

    return diag_map_reg_err(peripheral_diag(base, southbridge_gpio_reg, SOUTHBRIDGE_GPIO_REG_SIZE, phase),
                            ERR_SOUTHBRIDGE_GPIO_REG_INIT_VAL, ERR_SOUTHBRIDGE_GPIO_REG_WR);
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_node_gpio = GRP("node_gpio", 1, node_gpio_base, node_gpio_reg, NODE_GPIO_REG_SIZE);

const diag_reg_group_t diag_grp_southbridge_gpio = GRP("southbridge_gpio", 1, southbridge_gpio_base,
                                                       southbridge_gpio_reg, SOUTHBRIDGE_GPIO_REG_SIZE);
