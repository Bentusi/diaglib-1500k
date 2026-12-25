/**************************************************************************************************
 * Filename:   diag_reg_groups.c
 * Purpose:    芯片层寄存器组注册表：把 src/periph/ 下各外设文件的组描述符按固定顺序串起来，
 *             供调度器建片、基准快照、能力协商与主机模型枚举使用。
 *             换芯片 = 换一批 periph 文件 + 改这一张表；其余代码与本文件无关。
 *
 * 需求牵引（R2.1/R2.2/R2.3 寄存器诊断覆盖面）：
 *   本表登记了 23 个寄存器组、约 500 条寄存器描述，是寄存器级诊断、运行期基准
 *   采集、主机模拟模型和板级能力协商共用的“总目录”。组描述符（名字、通道数、
 *   基地址换算函数、寄存器表）定义在 src/periph/diag_*.c 里，本文件只按固定顺序
 *   引用它们，不再重复定义地址或偏移。
 *
 * 为什么顺序很重要：
 *   - 基准采集与主机模型按本表顺序遍历，主视图（can/uart）必须排在模式切换视图
 *     （can_extended/uart_clk）之前，否则模式切换视图可能先访问到未建立的寄存器单元；
 *   - 调度器建片也按表中顺序生成外设时间片，保证上电阶段先采完基准再执行写型检查；
 *   - 增删外设组时只需改本表和 diag_groups.h 的 extern 声明，引擎与调度器无需改动。
 *
 * 术语与约定：
 *   - 通道（channel）：同一控制器在芯片上的多个实例，例如 UART0/UART1，基地址由
 *     base(ch) 回调换算；base(ch)==0 表示该通道不存在或不可访问；
 *   - 模式切换视图（alt view）：同一段寄存器偏移在切换模式后含义改变，例如 UART 的
 *     分频寄存器在 DLAB 模式下复用普通寄存器偏移；模式切换视图只做显式模式切换下的
 *     访问，不参与运行期直读基准比对；
 *   - UNCONFIRMED：手册核对前的占位表项，只登记名字与偏移，任何引擎都会跳过，
 *     功能诊断查不到该寄存器时也会按“缺失”禁用；
 *   - 未引入 string.h 比较函数，是为了让诊断库在裸机环境下不依赖 libc 配置。
 * 合同需求:   R2.1 / R2.2 / R2.3：芯片层寄存器组入口（23 组 500 条）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "peripheral_reg.h"
#include "diag_groups.h"
#include <stddef.h>

/*
 * 注册表顺序说明：
 *   - 先总线/中断/DMA 等基础控制器，再接口外设（CAN/GPIO/加解密/PCIe/SPI/UART/
 *     SDIO/eMMC/HPET/I2C/PWM/GMAC），最后是 DDR ECC；
 *   - 模式切换视图（can_extended / uart_clk）紧跟在主视图之后：基准快照与主机模型都按
 *     “先主视图后模式切换视图”的顺序建表，顺序颠倒会让模式切换视图挂到未初始化的单元上；
 *   - ddr_ecc 整个组目前所有表项都是 UNCONFIRMED：只登记名字与偏移，核对手册前
 *     不会被任何引擎访问，因此也不会误报。
 */
static const diag_reg_group_t *const g_reg_groups[] = {
    &diag_grp_dma,
    &diag_grp_bridge_int_ctrl,
    &diag_grp_node_io_int,
    &diag_grp_ext_io_int,
    &diag_grp_cross_switch,
    &diag_grp_can,
    &diag_grp_can_extended,
    &diag_grp_node_gpio,
    &diag_grp_southbridge_gpio,
    &diag_grp_des,
    &diag_grp_aes,
    &diag_grp_pcie_conf,
    &diag_grp_pcie_port_conf,
    &diag_grp_spi,
    &diag_grp_uart,
    &diag_grp_uart_clk,
    &diag_grp_sdio,
    &diag_grp_emmc,
    &diag_grp_hpet,
    &diag_grp_i2c,
    &diag_grp_pwm,
    &diag_grp_gmac,
    &diag_grp_ddr_ecc, /* 表项全为 UNCONFIRMED：只登记名字与偏移，核对手册前不会被任何引擎访问 */
};

#define REG_GROUP_COUNT (sizeof(g_reg_groups) / sizeof(g_reg_groups[ 0 ]))

/*
 * 返回组注册表首地址，count 输出组数（本文件中的固定条目数）。
 * 调用方只读遍历；count 允许为 NULL。
 */
const diag_reg_group_t *const *diag_reg_groups(uint32_t *count)
{
    if (count != NULL)
    {
        *count = REG_GROUP_COUNT;
    }
    return g_reg_groups;
}

/*
 * 查询某组指定通道的基地址：组为空、base 回调为空或通道号越界都返回 0。
 * 返回 0 在库内表示“该通道不存在/不可访问”，调用方会跳过它而不是去访问地址 0。
 */
uint64_t diag_reg_group_base(const diag_reg_group_t *grp, uint64_t channel)
{
    if ((grp == NULL) || (grp->base == NULL) || (channel >= grp->channels))
    {
        return 0;
    }
    return grp->base(channel);
}

/*
 * 名字比较：逐字节比较，遇到不同或结尾即返回差值。
 * 不引入 string.h，避免诊断库在裸机 freestanding 环境下与业务侧 libc 配置耦合；
 * 返回 int 只是沿用 strcmp 习惯，调用方只关心是否为 0。
 */
static int compare_name(const char *a, const char *b)
{
    while ((*a != '\0') && (*a == *b))
    {
        a++;
        b++;
    }
    return (int)((unsigned char)*a - (unsigned char)*b);
}

/*
 * 判断一个外设组里是否存在带 CYCLE_READ 标记的寄存器。
 * 调度器用它决定运行期是否为该组建立只读时间片：如果没有周期可读项，排进运行
 * 序列只是空转，浪费窗口预算。组不存在返回 0。
 */
int diag_reg_group_has_cycle_read(const char *group_name)
{
    const diag_reg_group_t *grp = diag_reg_group_find(group_name);
    const reg_t            *reg;
    uint32_t                j;

    if (grp == NULL)
    {
        return 0;
    }
    for (j = 0, reg = grp->regs; j < grp->reg_cnt; j++, reg++)
    {
        if (NEED_CYCLE_READ_DIAG(reg))
        {
            return 1;
        }
    }
    return 0;
}

/*
 * 按组名在注册表中查找描述符，找不到或传入空指针返回 NULL。
 * 组名来自配置/功能诊断代码，是固定字符串常量，比较长度不大，线性查找足够。
 */
const diag_reg_group_t *diag_reg_group_find(const char *group_name)
{
    uint32_t i;

    if (group_name == NULL)
    {
        return NULL;
    }
    for (i = 0; i < REG_GROUP_COUNT; i++)
    {
        if (compare_name(g_reg_groups[ i ]->name, group_name) == 0)
        {
            return g_reg_groups[ i ];
        }
    }
    return NULL;
}

/*
 * 在指定组中按寄存器名查找描述项，供功能级诊断按名字取寄存器地址与位宽。
 * 未与手册核对的条目（IS_UNCONFIRMED）按“没有这条寄存器”处理：返回 NULL，
 * 功能项会因此判定前提缺失并禁用，而不是拿不确定偏移去访问硬件。
 */
const reg_t *diag_reg_lookup(const char *group_name, const char *reg_name)
{
    const diag_reg_group_t *grp = diag_reg_group_find(group_name);
    uint32_t                i;

    if ((grp == NULL) || (reg_name == NULL))
    {
        return NULL;
    }
    for (i = 0; i < grp->reg_cnt; i++)
    {
        if (compare_name(grp->regs[ i ].name, reg_name) == 0)
        {
            /* 未与手册核对的表项按"没有这条寄存器"处理：功能诊断会因此禁用 */
            return IS_UNCONFIRMED(&grp->regs[ i ]) ? NULL : &grp->regs[ i ];
        }
    }
    return NULL;
}

/*
 * 确认某条寄存器描述已与手册核对：清除 UNCONFIRMED 位，之后引擎才会访问它。
 * 只在开发/集成阶段由主机自检或板级初始化后调用，返回 0 成功、-1 找不到。
 * 注意：这是修改静态描述表的运行时状态，量产代码应在表定义时就写好标记，
 * 不要依赖运行期动态确认。
 */
int diag_reg_confirm(const char *group_name, const char *reg_name)
{
    const diag_reg_group_t *grp = diag_reg_group_find(group_name);
    reg_t                  *reg;
    uint32_t                i;

    if ((grp == NULL) || (reg_name == NULL))
    {
        return -1;
    }
    for (i = 0; i < grp->reg_cnt; i++)
    {
        reg = &grp->regs[ i ];
        if (compare_name(reg->name, reg_name) == 0)
        {
            reg->need_diag &= (uint32_t)~UNCONFIRMED;
            return 0;
        }
    }
    return -1;
}

/*
 * 功能级诊断的公共取址函数：返回“基地址 + 寄存器偏移”，同时带回字节宽度和比较位。
 * 任一环节缺失（组不存在、寄存器不存在/未确认、通道基址为 0）都返回 0 并把
 * width/mask 置 0，调用方据此判断该硬件前提是否具备。
 * width/mask 允许传 NULL，表示调用方不需要该信息；返回 0 也可能是合法地址 0，
 * 因此调用方应结合 width/mask 是否为 0 一起判断。
 */
uint64_t diag_reg_addr(const char *group_name, uint64_t channel, const char *reg_name, uint32_t *width,
                       uint64_t *mask)
{
    const diag_reg_group_t *grp = diag_reg_group_find(group_name);
    const reg_t            *reg;
    uint64_t                base;

    if (grp == NULL)
    {
        return 0; /* 芯片层没有这个外设组 */
    }
    if (width != NULL)
    {
        *width = 0;
    }
    if (mask != NULL)
    {
        *mask = 0;
    }
    reg  = diag_reg_lookup(group_name, reg_name);
    base = diag_reg_group_base(grp, channel);
    if ((reg == NULL) || (base == 0))
    {
        return 0;
    }
    if (width != NULL)
    {
        *width = reg->bitwidth / 8u;
    }
    if (mask != NULL)
    {
        *mask = reg->mask;
    }
    return base + reg->addr;
}
