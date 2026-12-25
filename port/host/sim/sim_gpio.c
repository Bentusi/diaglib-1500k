/**************************************************************************************************
 * Filename:   sim_gpio.c
 * Purpose:    GPIO 直连对的行为模型（主机模拟）：
 *             输入采样寄存器不再返回表里的静态值，而是按板级 gpio_pairs 清单，
 *             从"对端输出锁存寄存器的当前位"取电平——即真的把 输出→走线→输入 这条物理关系建起来。
 *             输出侧不需要挂钩：诊断写输出锁存时由扁平单元模型记住值，本模型读它即可。
 *
 *             SIM_FAULT_GPIO_STUCK → 输入恒为 0，模拟驱动器损坏/走线断开/上拉缺失，
 *             功能诊断在驱动高电平时必须报该对故障。
 *
 *             模拟原理（把硬件连线变成软件映射）：
 *               板级配置里的每个 gpio_pair 描述“输出端引脚 -> 输入端引脚”一条直连线。
 *               诊断写输出端寄存器时，普通单元模型记住锁存值；诊断读输入端寄存器时，
 *               本模型遍历所有连线，若当前地址正是某条线的输入端，就把该位清零后
 *               按对端输出锁存位重新填上。这样输出高/低会被输入采样真实看到，
 *               而其他未连线的引脚位保持不变（避免把整个端口的默认值抹掉）。
 *
 *             为什么只给输入寄存器挂读回调：
 *               输出锁存不需要模拟，普通单元模型已保存写入值；只有输入采样需要把
 *               “对端输出”映射过来，因此每个被连到的输入寄存器挂一个读回调即可。
 *               多个引脚共用同一个 8 位输入寄存器时会重复 attach，后挂覆盖前挂，
 *               但读回调遍历的是全局连线表，所以仍能同时处理该寄存器上的所有连线。
 **************************************************************************************************/

#include <stddef.h>
#include <string.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

/*
 * 模型参数：
 *   - 最多登记 16 条直连线（每对诊断引脚一条）；
 *   - node 侧共 32 个引脚，共用一个 32 位输入/输出寄存器；
 *   - 南桥侧 8 组、每组 8 个引脚，寄存器名按组号后缀区分（如 southbridge_gpio_i3）。
 * 这些数字与 src/periph/diag_gpio.c 的寄存器表保持一致，改表时需同步。
 */
#define SIM_GPIO_MAX_WIRE (16u)
#define SIM_GPIO_NODE_PINS (32u)
#define SIM_GPIO_SB_GROUP  (8u)
#define SIM_GPIO_SB_GROUPS (8u)

/*
 * 一条模拟连线：记录输入端寄存器/位和输出端寄存器/位。
 * 两端都归一化为物理地址（sim_gpio_key），因为诊断可能用缓存视图或非缓存视图访问。
 */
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

/*
 * 地址归一化：单元模型按去掉不可缓存基址后的地址索引，比较时要用同一口径。
 * 之所以不直接用 CACHE_TO_UNCACHE/TO_UNCAC 宏，是因为这里只需要与 sim_key 一致，
 * 用同一个 DIAG_PHYS_MASK 掩掉段基址即可。
 */
static uint64_t sim_gpio_key(uint64_t addr)
{
    return addr & DIAG_PHYS_MASK;
}

/*
 * 拼出南桥 GPIO 组寄存器名：prefix + 组号（0~7），例如 "southbridge_gpio_o" + 3。
 * 不用 snprintf 是为了保持主机模型与裸机代码风格一致，也避免引入格式化开销。
 */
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

/*
 * 把一个引脚的逻辑编号解析成输入寄存器地址、输出寄存器地址和引脚对应的位：
 *   - node 侧：32 引脚共享 node_gpio_i/node_gpio_o，引脚号直接作为位号；
 *   - 南桥侧：按 8 引脚分组定位寄存器，组内位号为 pin % 8；
 *   - 设备类型不认识、引脚越界或寄存器表查不到时返回 0（视为不可用，跳过不就报错）。
 * 与 src/feat/diag_feat_gpio.c 采用完全相同的命名和分组规则，两边必须同步维护。
 */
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

/*
 * 读输入采样寄存器：
 *   1) 先取出普通单元中的原始值；
 *   2) 遍历所有模拟连线，只处理输入端正好等于当前地址的那些线；
 *   3) 每处理一条线，先清掉该位，再根据对端输出锁存位决定是否置 1；
 *   4) 若注入 GPIO_STUCK 故障，则被清掉后不再置 1（输入恒低）。
 * 只修改有连线的位，其他位保留单元原值，避免读整个端口时把未配置引脚弄乱。
 */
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

/*
 * 按板级 gpio_pairs 清单建立模拟连线：
 *   对每一对引脚，分别解析输入端和输出端的寄存器地址与位号；
 *   两端都有效才登记，然后给输入端寄存器挂读回调。
 * 多条连线可能落在同一个输入寄存器上，重复挂载会覆盖为同一个回调函数（遍历全局表），
 * 因此功能上等价于“该寄存器挂一次”。未配置或越界的引脚直接跳过，不产生模型。
 */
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

/* 清空连线表与计数，供每次测试重新建板时调用。 */
void sim_gpio_reset(void)
{
    memset(g_wires, 0, sizeof(g_wires));
    g_wire_cnt = 0;
}
