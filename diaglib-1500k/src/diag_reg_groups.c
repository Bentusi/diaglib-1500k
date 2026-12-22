/**************************************************************************************************
 * Filename:   diag_reg_groups.c
 * Purpose:    芯片层寄存器组注册表：把 src/periph/ 下各外设文件的组描述符按固定顺序串起来，
 *             供调度器建片、基线快照、能力协商与主机模型枚举使用。
 *             换芯片 = 换一批 periph 文件 + 改这一张表；其余代码与本文件无关。
 * 合同需求:   R2.1 / R2.2 / R2.3：芯片层寄存器组入口（23 组 500 条）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "peripheral_reg.h"
#include "diag_groups.h"
#include <stddef.h>

/* 别名视图（can_extended / uart_clk）排在各自主视图之后：基线快照与主机模型
   都按"先主视图后别名视图"的顺序建表，顺序颠倒会让别名视图挂到未初始化的单元上。 */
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

const diag_reg_group_t *const *diag_reg_groups(uint32_t *count)
{
    if (count != NULL)
    {
        *count = REG_GROUP_COUNT;
    }
    return g_reg_groups;
}

uint64_t diag_reg_group_base(const diag_reg_group_t *grp, uint64_t channel)
{
    if ((grp == NULL) || (grp->base == NULL) || (channel >= grp->channels))
    {
        return 0;
    }
    return grp->base(channel);
}

/* 名字比较：不引入 string.h，避免诊断库与业务侧 libc 配置耦合 */
static int compare_name(const char *a, const char *b)
{
    while ((*a != '\0') && (*a == *b))
    {
        a++;
        b++;
    }
    return (int)((unsigned char)*a - (unsigned char)*b);
}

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
