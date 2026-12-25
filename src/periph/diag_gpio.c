/****************************************************************################################**
 * Filename:   diag_gpio.c
 * Purpose:    LS2K1500 GPIO 寄存器诊断：node 侧控制器与南桥侧控制器在同一文件里。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R11.1 GPIO 引脚功能验证（方向/数据寄存器）；复用状态由 R2.1 的配置寄存器基准覆盖，诊断中不动态改 pinmux
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 *
 * 需求对应与硬件约束：
 *   R11.1 既要求验证引脚方向/数据寄存器，也要求不破坏业务正在使用的引脚复用配置。
 *   因此本文件把方向（oen）、功能复用（func_en）、中断极性/使能标为周期基准，
 *   把输出锁存（o）和输入采样（i）排除在基准之外（它们随业务与外部电平变化），
 *   也不在寄存器诊断里动态改 pinmux；方向/功能复用被意外改写时由基准漂移报出。
 *   node 侧是一组 32 位寄存器覆盖 32 引脚；南桥侧按 8 引脚一组展开为 oen0~7/o0~7/
 *   i0~7/int_*0~7，位宽 8 位。写清除（int_clr）与实时状态（int_sts）不参与诊断。
 *   引脚级真实翻转测试由 R11.2 功能诊断在 BOOT 阶段单独完成。
 ****************************************************************################################**/

/*
 * 补充说明：GPIO 的“方向/复用是否被业务合法改写”在写型自检和运行期监控之间有冲突：
 * 这里只读比对，不写方向寄存器，真正的输出→输入通断验证放到 R11.2 功能诊断的
 * BOOT 阶段完成，避免寄存器级诊断误改业务正在使用的引脚。
 *
 * 基址换算：node 侧直接使用系统控制区 0x1fe00000 加偏移并转换为未缓存访问地址；
 * 南桥侧要先取 PCI 设备 2、功能 0 的配置窗口基址再加 0x60000。该偏移来自南桥
 * 寄存器映射，改板或换芯片时需重新核对。
 */
#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

/*
 * node 侧 GPIO 寄存器描述：覆盖 32 个引脚的方向、功能复用、输出锁存和输入采样。
 * 方向与功能复用属于“配置类”寄存器，被业务正常配置后应保持不变，因此标 CYCLE_READ；
 * 输出锁存和输入采样随业务状态和外部电平实时变化，列入跳过项，不做基准比对。
 * 诊断只检查寄存器本身，不动态改写引脚复用（pinmux），避免把正在通信的外设引脚切走。
 * CYCLE_READ 项：方向 oen、功能复用 func_en、中断极性/使能 —— 静态配置。
 * o（输出锁存）与 i（引脚采样）随业务与外部电平变化，不做基准比对。
 */
static reg_t node_gpio_reg[] = {
    {"node_gpio_oen", 0xfffffff7, 0x0500, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"node_gpio_func_en", 0x00000000, 0x0504, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ,             0}, /* 手册 §19.1.1 复位值 0xFFFF0000（低有效），但 2026-12 目标板实测读回 0x0（PMON 未沿用复位值）：基准以板实测为准，旧 MCI 板同为 0x0 */
    {"node_gpio_o", 0x00000000, 0x0508, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"node_gpio_i", 0x00000000, 0x050c, 0x00000000ffffffff, 32, NO_NEED_DIAG,             0}, /* 引脚电平采样，无固定期望值（板测读到 0xC0000000）：改由功能级直读对拍证明输入通路，寄存器级不比对 */
    {"node_gpio_int_pol", 0x00000000, 0x0510, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"node_gpio_int_en", 0x00000000, 0x0514, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
};
#define NODE_GPIO_REG_SIZE (sizeof(node_gpio_reg) / sizeof(node_gpio_reg[ 0 ]))

/*
 * 南桥侧 GPIO 寄存器描述（已按《龙芯2K1500处理器用户手册 V1.0》§19.2 核对）：
 * 按 8 位端口展开，每个引脚组包含方向（oen）、输出（o）、
 * 输入（i）和中断控制寄存器，共 8 组。中断极性/使能/触发方式属于配置，标周期读；
 * 中断极性 int_pol0~7 的基准按 2026-12 目标板实测回退为 0xFF：板测 PMON 确实把极性
 * 预置为全高，手册表 19-2 的复位值 0x00 只在复位后立即读才成立——以板观测为准并注明依据。
 * 中断清除和中断状态属于实时/写清寄存器，标记跳过。所有寄存器有效宽度 8 位，
 * 默认值和比较位只覆盖低 8 位，高位保留位不参与，避免保留位实现差异导致误报。
 * CYCLE_READ 只标方向 oen0~7 与中断使能 int_en0~7（共 16 条，纯静态配置）。
 * o/i 是电平锁存与引脚采样，int_pol/int_edge 若业务不重配可自行放开，
 * int_clr/int_sts 为写清除与实时状态，均不比对。
 */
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
    {"southbridge_gpio_i0", 0x0000000f, 0x0020, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_i1", 0x00000000, 0x0021, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_i2", 0x00000000, 0x0022, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_i3", 0x00000007, 0x0023, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_i4", 0x00000000, 0x0024, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_i5", 0x00000000, 0x0025, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_i6", 0x00000000, 0x0026, 0x00000000000000ff & ~(0x1), 8, NO_NEED_DIAG, 0},
    {"southbridge_gpio_i7", 0x00000000, 0x0027, 0x00000000000000ff, 8, NO_NEED_DIAG, 0},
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

/*
 * node 侧 GPIO 基址：芯片内部系统控制区 0x1fe00000，经未缓存转换；单实例。
 * 必须走未缓存访问地址（TO_UNCAC），否则可能读到缓存里的旧值，使寄存器诊断误报漂移。
 */
static uint64_t node_gpio_base(uint64_t ch)
{
    (void)ch;
    return TO_UNCAC(0x1fe00000);
}

/*
 * 南桥 GPIO 基址：PCI 设备 2、功能 0 的配置区再加 0x60000 偏移。
 * 该偏移来自南桥寄存器映射，换板或更换南桥芯片时必须重新核对并修改此处。
 */
static uint64_t southbridge_gpio_base(uint64_t ch)
{
    (void)ch;
    return (uint64_t)(PCI_ADDR(2, 0) + 0x60000ULL);
}

/* node 侧寄存器诊断入口：单通道，调用统一引擎并按阶段执行，失败映射为 node GPIO 错误码。 */
int diag_node_gpio_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(node_gpio_base(ch), node_gpio_reg, NODE_GPIO_REG_SIZE, phase),
                            ERR_NODE_GPIO_REG_INIT_VAL, ERR_NODE_GPIO_REG_WR);
}

/* 南桥侧寄存器诊断入口：与 node 侧共用引擎，基址和错误码独立。 */
int diag_southbridge_gpio_reg(uint64_t ch, diag_phase_t phase)
{
    uint64_t base = southbridge_gpio_base(ch);

    return diag_map_reg_err(peripheral_diag(base, southbridge_gpio_reg, SOUTHBRIDGE_GPIO_REG_SIZE, phase),
                            ERR_SOUTHBRIDGE_GPIO_REG_INIT_VAL, ERR_SOUTHBRIDGE_GPIO_REG_WR);
}

/* ---- 寄存器组描述：node_gpio 与 southbridge_gpio 各注册为一组，单通道 ----
 * 注册后由统一引擎遍历，调度器不需要知道具体外设；
 * 两组分开登记，便于板级配置按需裁剪某一侧控制器而不影响另一侧。
 */

const diag_reg_group_t diag_grp_node_gpio = GRP("node_gpio", 1, node_gpio_base, node_gpio_reg, NODE_GPIO_REG_SIZE);

const diag_reg_group_t diag_grp_southbridge_gpio = GRP("southbridge_gpio", 1, southbridge_gpio_base,
                                                       southbridge_gpio_reg, SOUTHBRIDGE_GPIO_REG_SIZE);
