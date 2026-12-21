/**************************************************************************************************
 * Filename:   sim_gpio.c
 * Purpose:    GPIO 直连对的行为模型（主机模拟）：
 *             输入采样寄存器不再返回表里的静态值，而是按板级 gpio_pairs 清单，
 *             从"对端输出锁存寄存器的当前位"取电平——即真的把 输出→走线→输入 这条物理关系建起来。
 *             输出侧不需要挂钩：诊断写输出锁存时由扁平单元模型记住值，本模型读它即可。
 *
 *             SIM_FAULT_GPIO_STUCK → 输入恒为 0，模拟驱动器损坏/走线断开/上拉缺失，
 *             功能诊断在驱动高电平时必须报该对故障。
 **************************************************************************************************/

#include <stddef.h>
#include <string.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

#define SIM_GPIO_MAX_WIRE (16u)
#define SIM_GPIO_NODE_PINS (32u)
#define SIM_GPIO_SB_GROUP  (8u)
#define SIM_GPIO_SB_GROUPS (8u)

typedef struct
{
    uint64_t in_reg;  /* 输入采样寄存器地址 */
    uint64_t in_bit;
    uint64_t out_reg; /* 直连的输出锁存寄存器地址 */
    uint64_t out_bit;
    uint8_t  used;
} sim_gpio_wire_t;

static sim_gpio_wire_t g_wires[ SIM_GPIO_MAX_WIRE ];
static uint32_t        g_wire_cnt;

/* 地址归一化：单元模型按去掉不可缓存基址后的地址索引，比较时要用同一口径 */
static uint64_t sim_gpio_key(uint64_t addr)
{
    return addr & DIAG_PHYS_MASK;
}

static void sim_gpio_name(char *buf, const char *prefix, uint32_t grp)
{
    uint32_t i = 0;

    while (prefix[ i ] != '\0')
    {
        buf[ i ] = prefix[ i ];
        i++;
    }
    buf[ i ]     = (char)('0' + (grp % 10u));
    buf[ i + 1 ] = '\0';
}

/* 解析一个引脚的 输入采样 与 输出锁存 地址（与 src/feat/diag_feat_gpio.c 同一套命名规则） */
static int sim_gpio_pin(uint8_t dev, uint8_t pin, uint64_t *i_addr, uint64_t *o_addr, uint64_t *bit)
{
    char nm[ 40 ];

    if (dev == DIAG_GPIO_DEV_NODE)
    {
        if (pin >= SIM_GPIO_NODE_PINS)
        {
            return 0;
        }
        *i_addr = diag_reg_addr("node_gpio", 0, "node_gpio_i", NULL, NULL);
        *o_addr = diag_reg_addr("node_gpio", 0, "node_gpio_o", NULL, NULL);
        *bit    = 1ull << pin;
    }
    else if (dev == DIAG_GPIO_DEV_SOUTHBRIDGE)
    {
        uint32_t grp = pin / SIM_GPIO_SB_GROUP;
        uint32_t b   = pin % SIM_GPIO_SB_GROUP;

        if (pin >= (SIM_GPIO_SB_GROUPS * SIM_GPIO_SB_GROUP))
        {
            return 0;
        }
        sim_gpio_name(nm, "southbridge_gpio_i", grp);
        *i_addr = diag_reg_addr("southbridge_gpio", 0, nm, NULL, NULL);
        sim_gpio_name(nm, "southbridge_gpio_o", grp);
        *o_addr = diag_reg_addr("southbridge_gpio", 0, nm, NULL, NULL);
        *bit    = 1ull << b;
    }
    else
    {
        return 0;
    }
    return ((*i_addr != 0) && (*o_addr != 0)) ? 1 : 0;
}

static uint64_t sim_gpio_read_input(uint64_t addr, uint32_t width, void *ctx)
{
    uint64_t  v     = diag_sim_cell_read(addr, width);
    uint32_t  i;
    (void)ctx;

    for (i = 0; i < g_wire_cnt; i++)
    {
        if (!g_wires[ i ].used || (g_wires[ i ].in_reg != sim_gpio_key(addr)))
        {
            continue;
        }
        v &= ~g_wires[ i ].in_bit;
        if ((diag_sim_faulted() & SIM_FAULT_GPIO_STUCK) != 0)
        {
            continue; /* 引脚被钉在低电平 */
        }
        if ((diag_sim_cell_read(g_wires[ i ].out_reg, 4) & g_wires[ i ].out_bit) != 0)
        {
            v |= g_wires[ i ].in_bit;
        }
    }
    return v;
}

void sim_gpio_attach(const diag_board_conf_t *board)
{
    uint32_t i;

    g_wire_cnt = 0;
    if ((board == NULL) || (board->gpio_pairs == NULL))
    {
        return;
    }
    for (i = 0; i < board->gpio_cnt; i++)
    {
        const diag_gpio_pair_t *pr = &board->gpio_pairs[ i ];
        uint64_t                in_reg, in_o_unused, in_bit;
        uint64_t                out_i_unused, out_reg, out_bit;

        if (g_wire_cnt >= SIM_GPIO_MAX_WIRE)
        {
            break;
        }
        if ((sim_gpio_pin(pr->in_dev, pr->in_pin, &in_reg, &in_o_unused, &in_bit) == 0) ||
            (sim_gpio_pin(pr->out_dev, pr->out_pin, &out_i_unused, &out_reg, &out_bit) == 0))
        {
            continue;
        }
        (void)in_o_unused;
        (void)out_i_unused;
        g_wires[ g_wire_cnt ].used     = 1;
        g_wires[ g_wire_cnt ].in_reg   = sim_gpio_key(in_reg);
        g_wires[ g_wire_cnt ].in_bit   = in_bit;
        g_wires[ g_wire_cnt ].out_reg  = sim_gpio_key(out_reg);
        g_wires[ g_wire_cnt ].out_bit  = out_bit;
        g_wire_cnt++;
        /* 同一输入寄存器只需挂一次（多个引脚可能共享一个 8 位组） */
        diag_sim_attach(in_reg, sim_gpio_read_input, NULL, NULL);
    }
}

void sim_gpio_reset(void)
{
    memset(g_wires, 0, sizeof(g_wires));
    g_wire_cnt = 0;
}
