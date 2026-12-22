/**************************************************************************************************
 * Filename:   diag_feat_gpio.c
 * Purpose:    GPIO 直连环回功能诊断：一对物理直连的 GPIO（输出 → 输入）上，
 *             输出端翻转电平、输入端采样比对，验证引脚驱动与输入采样整条通路。
 *             对应进度报告"GPIO 50%"里缺的功能部分（寄存器级只证明控制器寄存器可读写）。
 *
 *             对硬件/系统的设计要求（缺任一条该项从清单里跳过，记为缺失）：
 *               1) 板上必须有真实直连的 GPIO 对：输出引脚 → 输入引脚，中间不得经过
 *                  电平转换以外的有源器件；单向/三态/仅测试点网络不构成闭环，不能填入。
 *                  推荐做法：预留一对相邻 GPIO 专用于自检（或 0Ω 可选贴），不与业务复用。
 *               2) 两端方向必须可由诊断库改写（oen 可写），诊断期间该引脚不得被业务持有：
 *                  本项会临时把输出端配成输出、输入端配成输入，完事按原值恢复方向与输出锁存。
 *               3) 输入端要有确定态：直连网络上的下拉/上拉需实贴，否则输出端高阻时输入不定；
 *                  本诊断在采样前已让输出端确定驱动为 0 或 1，因此不依赖外部上下拉取值，
 *                  但上下拉缺失会让"驱动能力不足"这类故障更难暴露。
 *               4) 跨芯片/跨板的直连要考虑电平域与走线延迟，采样前的稳定时间由
 *                  GPIO_SETTLE_US 给出；上板如有容性负载需要加大，改本文件常量即可。
 *               5) 移植层须提供 delay_us。
 *
 *             寄存器一律按"组名 + 名字"取自芯片层表（src/periph/diag_gpio.c），
 *             node 侧是 32-bit 单寄存器按位操作，南桥侧是按 8 位一组展开（oen0~oen7 / o0~o7 / i0~i7），
 *             本文件按引脚号算出组号与位序，不出现任何地址常量。
 *
 *             [待手册核对]：oen 位极性按"1=输出"处理（node 侧默认值 0xfffffff7、
 *             南桥侧 oen0 默认 0x000000f0 与该假设自洽）。若手册为反逻辑，只需翻转本文件的
 *             GPIO_OEN_OUTPUT / 输入配置两处写入值，判定逻辑不变。
 * 合同需求:   R11.2 通过硬件设计中的 GPIO 直连验证引脚基本功能（输出翻转→输入采样，成对比对）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_io.h"
#include "diaglib/diag_internal.h"
#include "diaglib/errno_diag.h"

#define GPIO_NODE_PINS (32u) /* node 侧一个 32-bit 寄存器覆盖 32 个引脚 */
#define GPIO_SB_GROUP  (8u)  /* 南桥侧每组 8 个引脚 */
#define GPIO_SB_GROUPS (8u)  /* oen0~oen7 */
#define GPIO_SETTLE_US (20u) /* 输出翻转后到采样的稳定时间 */

/* 一个引脚的三件套：方向、输出锁存、输入采样，连同访问宽度与位掩码 */
typedef struct
{
    uint64_t oen;
    uint64_t o;
    uint64_t i;
    uint64_t oen_mask;
    uint64_t o_mask;
    uint64_t i_mask;
    uint32_t oen_w;
    uint32_t o_w;
    uint32_t i_w;
} gpio_pin_t;

static uint64_t gpio_read_by_width(uint64_t addr, uint32_t w)
{
    if (w == 8u)
    {
        return readq(addr);
    }
    if (w == 2u)
    {
        return readw(addr);
    }
    if (w == 1u)
    {
        return readb(addr);
    }
    return readl(addr);
}

static void gpio_write_by_width(uint64_t val, uint64_t addr, uint32_t w)
{
    if (w == 8u)
    {
        writeq(val, addr);
    }
    else if (w == 2u)
    {
        writew(val, addr);
    }
    else if (w == 1u)
    {
        writeb(val, addr);
    }
    else
    {
        writel(val, addr);
    }
}

/* 拼出南桥侧按组展开的寄存器名：prefix + 个位组号（oen0/o3/i7…） */
static void gpio_sb_name(char *buf, const char *prefix, uint32_t grp)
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

static int gpio_pin_resolve(uint8_t dev, uint8_t pin, gpio_pin_t *p)
{
    char     nm[40];
    uint64_t table_mask;
    uint64_t bit_mask;

    p->oen = 0;
    p->o   = 0;
    p->i   = 0;
    if (dev == DIAG_GPIO_DEV_NODE)
    {
        if (pin >= GPIO_NODE_PINS)
        {
            return 0;
        }
        p->oen = diag_reg_addr("node_gpio", 0, "node_gpio_oen", &p->oen_w, NULL);
        p->o   = diag_reg_addr("node_gpio", 0, "node_gpio_o", &p->o_w, NULL);
        p->i   = diag_reg_addr("node_gpio", 0, "node_gpio_i", &p->i_w, &table_mask);
        bit_mask = 1ull << pin;
    }
    else if (dev == DIAG_GPIO_DEV_SOUTHBRIDGE)
    {
        uint32_t grp = pin / GPIO_SB_GROUP;
        uint32_t bit = pin % GPIO_SB_GROUP;

        if (pin >= (GPIO_SB_GROUPS * GPIO_SB_GROUP))
        {
            return 0;
        }
        gpio_sb_name(nm, "southbridge_gpio_oen", grp);
        p->oen = diag_reg_addr("southbridge_gpio", 0, nm, &p->oen_w, NULL);
        gpio_sb_name(nm, "southbridge_gpio_o", grp);
        p->o = diag_reg_addr("southbridge_gpio", 0, nm, &p->o_w, NULL);
        gpio_sb_name(nm, "southbridge_gpio_i", grp);
        p->i = diag_reg_addr("southbridge_gpio", 0, nm, &p->i_w, &table_mask);
        bit_mask = 1ull << bit;
    }
    else
    {
        return 0;
    }

    /* 表里的有效位决定该引脚是否可诊断：例如被业务/硬件占用的位会从掩码里剔掉，
       本项对该位直接判"前提不成立"而不是给出一个假的失败。 */
    if ((p->oen == 0) || (p->o == 0) || (p->i == 0) || ((table_mask & bit_mask) == 0))
    {
        return 0;
    }
    p->oen_mask = bit_mask;
    p->o_mask   = bit_mask;
    p->i_mask   = bit_mask;
    return 1;
}

/* 采样输入端的逻辑电平（0/1） */
static uint64_t gpio_sample(const gpio_pin_t *in)
{
    return (gpio_read_by_width(in->i, in->i_w) & in->i_mask) ? 1u : 0u;
}

/* 一对引脚的通断测试：两个电平各驱动一次并采样。返回 0 通过，非 0 为该对故障。 */
static int gpio_probe_pair(const diag_gpio_pair_t *pr)
{
    gpio_pin_t out, in;
    uint64_t   out_oen_orig, out_o_orig, in_oen_orig;
    uint64_t   got;
    int        level;

    if ((gpio_pin_resolve(pr->out_dev, pr->out_pin, &out) == 0) ||
        (gpio_pin_resolve(pr->in_dev, pr->in_pin, &in) == 0))
    {
        DIAG_LOG("diag: gpio pair out=%u/%u in=%u/%u disabled, chip table lacks oen/o/i\r\n", pr->out_dev,
                 pr->out_pin, pr->in_dev, pr->in_pin);
        return 0; /* 表里没有 = 该芯片不按本文件的方式提供 GPIO，禁用而非误判 */
    }

    out_oen_orig = gpio_read_by_width(out.oen, out.oen_w);
    out_o_orig   = gpio_read_by_width(out.o, out.o_w);
    in_oen_orig  = gpio_read_by_width(in.oen, in.oen_w);

    /* 输出端配成输出并先驱动低，输入端配成输入 */
    gpio_write_by_width(out_oen_orig | out.oen_mask, out.oen, out.oen_w);
    gpio_write_by_width(out_o_orig & (uint64_t) ~out.o_mask, out.o, out.o_w);
    gpio_write_by_width(in_oen_orig & (uint64_t) ~in.oen_mask, in.oen, in.oen_w);
    (void)diag_feat_wait_us(GPIO_SETTLE_US);

    for (level = 0; level < 2; level++)
    {
        uint64_t want = (uint64_t)level;

        if (want == 0u)
        {
            gpio_write_by_width(gpio_read_by_width(out.o, out.o_w) & (uint64_t) ~out.o_mask, out.o, out.o_w);
        }
        else
        {
            gpio_write_by_width(gpio_read_by_width(out.o, out.o_w) | out.o_mask, out.o, out.o_w);
        }
        (void)diag_feat_wait_us(GPIO_SETTLE_US);

        got = gpio_sample(&in);
        if (got != want)
        {
            DIAG_LOG("diag: gpio pair out=%u/%u in=%u/%u stuck: drive=%lu got=%lu\r\n", pr->out_dev, pr->out_pin,
                     pr->in_dev, pr->in_pin, (unsigned long)want, (unsigned long)got);
            /* 故障也要恢复现场 */
            gpio_write_by_width(out_oen_orig, out.oen, out.oen_w);
            gpio_write_by_width(out_o_orig, out.o, out.o_w);
            gpio_write_by_width(in_oen_orig, in.oen, in.oen_w);
            return ERR_GPIO_FUNC;
        }
    }

    gpio_write_by_width(out_oen_orig, out.oen, out.oen_w);
    gpio_write_by_width(out_o_orig, out.o, out.o_w);
    gpio_write_by_width(in_oen_orig, in.oen, in.oen_w);
    return 0;
}

/* 该对引脚在芯片层表里是否齐备（不访问硬件） */
static int gpio_pair_addressable(const diag_gpio_pair_t *pr)
{
    gpio_pin_t out, in;

    return ((gpio_pin_resolve(pr->out_dev, pr->out_pin, &out) == 1) &&
            (gpio_pin_resolve(pr->in_dev, pr->in_pin, &in) == 1));
}

int diag_feat_gpio_ready(void)
{
    const diag_board_conf_t *board = diag_board();
    uint32_t                 i;

    if ((board == NULL) || (board->gpio_pairs == NULL) || (board->gpio_cnt == 0) || !diag_feat_can_wait())
    {
        return 0;
    }
    for (i = 0; i < board->gpio_cnt; i++)
    {
        if (gpio_pair_addressable(&board->gpio_pairs[ i ]))
        {
            return 1;
        }
    }
    return 0;
}

int diag_feat_gpio_exec(uint64_t arg, diag_phase_t phase)
{
    const diag_board_conf_t *board = diag_board();
    uint32_t                 i;

    (void)arg;
    /* 翻转会驱动引脚，只在 BOOT 做 */
    if ((phase != DIAG_PHASE_BOOT) || (board == NULL) || (board->gpio_pairs == NULL))
    {
        return 0;
    }
    for (i = 0; i < board->gpio_cnt; i++)
    {
        int r = gpio_probe_pair(&board->gpio_pairs[ i ]);
        if (r != 0)
        {
            return r;
        }
    }
    return 0;
}
