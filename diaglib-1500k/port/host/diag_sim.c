/**************************************************************************************************
 * Filename:   diag_sim.c
 * Purpose:    主机模拟端口（DIAG_HOST_SIM）：诊断库模拟硬件，
 *               1) 时间片调度确实按窗口推进、一轮收尾、不超时间片；
 *               2) 运行阶段对外设的写次数恒为 0；
 *               3) 上电全诊断能真跑通每一项。
 **************************************************************************************************/

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "diaglib/diag_api.h"
#include "diaglib/diag_config.h"
#include "diaglib/diag_io.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/conf_reg.h"
#include "diaglib/inst_diag.h"
#include "diaglib/gen_reg_diag.h"

/* ---- 寄存器单元模型 ---- */

#define SIM_SLOTS (8192u)

typedef struct
{
    uint64_t key;        /* 归一化地址（去掉不可缓存段基址） */
    uint64_t view_addr;  /* 别名视图的选择寄存器归一化地址，0 = 本单元无别名视图 */
    uint64_t val;        /* 主视图当前值 */
    uint64_t writable;   /* 主视图可写位 */
    uint64_t alt_val;    /* 别名视图当前值 */
    uint64_t alt_writable;
    uint64_t mode_mask;  /* 命中别名视图所需的位掩码 */
    uint64_t mode_val;   /* 命中别名视图所需的取值 */
    uint8_t  used;
} sim_cell_t;

static sim_cell_t g_cells[ SIM_SLOTS ];

static uint64_t g_reads;
static uint64_t g_writes;
static uint64_t g_run_writes; /* 运行阶段落到硬件模型的写：必须恒为 0 */
static uint64_t g_run_reads;
static uint64_t g_now_base;
static int      g_in_crit;

static uint64_t sim_key(uint64_t addr)
{
    return addr & DIAG_PHYS_MASK;
}

static sim_cell_t *sim_cell(uint64_t key, int create)
{
    uint32_t    i = (uint32_t)(((key >> 4) ^ (key >> 26) ^ (key >> 44)) & (SIM_SLOTS - 1u));
    sim_cell_t *free_slot = NULL;
    uint32_t    n;
    sim_cell_t *c;

    for (n = 0; n < SIM_SLOTS; n++)
    {
        c = &g_cells[ i ];
        if (c->used && (c->key == key))
        {
            return c;
        }
        if (!c->used && (free_slot == NULL))
        {
            free_slot = c;
        }
        i = (i + 1) & (SIM_SLOTS - 1u);
    }

    if ((free_slot == NULL) || !create)
    {
        return NULL;
    }
    memset(free_slot, 0, sizeof(*free_slot));
    free_slot->used = 1;
    free_slot->key  = key;
    return free_slot;
}

/* 本单元当前处于哪个视图。
   视图选择寄存器本身（key == view_addr）只在主视图可见：对它读写都不能走别名视图，
   否则诊断"切过去再切回来"时那次恢复写会落到 alt_val，模型永久停在别名视图，
   主视图的值就再也没有被还原过（表现为运行期基线比对大面积误报）。 */
static int sim_alt_active(const sim_cell_t *c, uint64_t key)
{
    const sim_cell_t *mode;

    if ((c->view_addr == 0) || (c->view_addr == key))
    {
        return 0;
    }
    mode = sim_cell(c->view_addr, 0);
    if (mode == NULL)
    {
        return 0;
    }
    return ((mode->val & c->mode_mask) == c->mode_val) ? 1 : 0;
}

/*
 * 模拟时基：按"模型访问量"计费，而不是每次调用 +1us。
 * 这样一次寄存器级诊断的耗时与其访问条数成正比，调度器的窗口时间窗才会真的生效，
 * 主机上量出来的相对耗时比例也能大致对应板级行为（绝对值当然仍需上板标定）。
 */
#define SIM_US_PER_ACCESS (3u)

uint64_t diag_port_now_us(void)
{
    return g_now_base;
}

static void charge_time(void)
{
    g_now_base += SIM_US_PER_ACCESS;
}

/* 让纯 CPU 诊断项也消耗模拟时间 */
void diag_sim_burn_us(uint32_t us)
{
    g_now_base += us;
}

uint64_t diag_sim_read(uint64_t addr, uint32_t width)
{
    sim_cell_t *c    = sim_cell(sim_key(addr), 1);
    uint64_t    raw  = 0;
    uint64_t    mask = (width >= 8) ? 0xFFFFFFFFFFFFFFFFULL : ((1ULL << (width * 8)) - 1);

    if (c != NULL)
    {
        raw = sim_alt_active(c, sim_key(addr)) ? c->alt_val : c->val;
    }
    g_reads++;
    charge_time();
    if (diag_phase() == DIAG_PHASE_RUN)
    {
        g_run_reads++;
    }
    return raw & mask;
}

void diag_sim_write(uint64_t addr, uint32_t width, uint64_t val)
{
    sim_cell_t *c    = sim_cell(sim_key(addr), 1);
    uint64_t    mask = (width >= 8) ? 0xFFFFFFFFFFFFFFFFULL : ((1ULL << (width * 8)) - 1);

    g_writes++;
    charge_time();
    if (diag_phase() == DIAG_PHASE_RUN)
    {
        g_run_writes++; /* 只有绕过库内写门禁才会累加到这里，sample 以此断言 */
    }
    if (c != NULL)
    {
        /* 只更新"本次访问宽度 ∩ 该寄存器可写位"覆盖到的位，其余位保持原值。
           注意不能写成 (val & ~mask)：那会把不可写位清零，与硬件语义相反。 */
        if (sim_alt_active(c, sim_key(addr)))
        {
            uint64_t wmask = c->alt_writable & mask;
            c->alt_val = (c->alt_val & ~wmask) | (val & wmask);
        }
        else
        {
            uint64_t wmask = c->writable & mask;
            c->val = (c->val & ~wmask) | (val & wmask);
        }
    }
}

/* 2K1500 的 PCIe 配置空间基址：模拟环境给一套稳定且互不重叠的假基址。
   每个 device 留 16MB、每个 function 留 1MB，够容纳各表内最大偏移
   （南桥 GPIO 在 PCI(2,0)+0x60000，HPET 在 +0x40000，PWM 在 +0x20000+ch<<8）。
   间距若小于表内偏移跨度，不同设备的寄存器会在扁平地址模型里互相踩到。 */
uint64_t diag_sim_pci_addr(uint32_t dev, uint32_t func)
{
    return TO_UNCAC(0x20000000ULL + (((uint64_t)dev) << 24) + (((uint64_t)func) << 20));
}

/* ---- 用库里的描述表建立"完美硬件" ---- */

static uint64_t cell_writable(const reg_t *reg)
{
    if (IS_KEEP_RO(reg))
    {
        return 0;
    }
    /* 只有标了 READ_WRITE 的项才允许按 mask 写入；
       只标 READ_ONLY 的项写入无效，模型天然复现只读语义 */
    return ((reg->need_diag & READ_WRITE) != 0) ? reg->mask : 0;
}

static void seed_alt_view(const diag_reg_group_t *grp, uint64_t base)
{
    const diag_reg_group_t *src = diag_reg_group_find(grp->alt_of);
    sim_cell_t             *c;
    uint32_t                i;
    uint64_t                key;

    if (src == NULL)
    {
        return;
    }
    for (i = 0; i < grp->reg_cnt; i++)
    {
        key = sim_key(base) + grp->regs[ i ].addr;
        c   = sim_cell(key, 1);
        if (c == NULL)
        {
            continue;
        }
        c->alt_val      = grp->regs[ i ].defaultv;
        c->alt_writable = cell_writable(&grp->regs[ i ]);
        c->view_addr    = sim_key(base) + grp->mode_off;
        c->mode_mask    = grp->mode_mask;
        c->mode_val     = grp->mode_val;
    }

    /* 模式选择寄存器必须可写，否则视图切不过去 */
    c = sim_cell(sim_key(base) + grp->mode_off, 1);
    if (c != NULL)
    {
        c->writable |= grp->mode_mask;
    }
}

static void seed_primary(const diag_reg_group_t *grp, uint64_t base)
{
    sim_cell_t *c;
    uint32_t    i;

    for (i = 0; i < grp->reg_cnt; i++)
    {
        c = sim_cell(sim_key(base) + grp->regs[ i ].addr, 1);
        if (c == NULL)
        {
            continue;
        }
        c->val      = grp->regs[ i ].defaultv;
        c->writable = cell_writable(&grp->regs[ i ]);
    }
}

void diag_sim_seed(void)
{
    const diag_reg_group_t *const *grp;
    const conf_reg_item_t  *item;
    uint32_t                n = 0, i, j;
    uint64_t                ch, base;

    memset(g_cells, 0, sizeof(g_cells));
    g_reads = g_writes = g_run_writes = g_run_reads = 0;
    g_in_crit                                         = 0;

    grp = diag_reg_groups(&n);

    /* 先铺主视图，再挂别名视图，顺序不能颠倒 */
    for (i = 0; i < n; i++)
    {
        if (grp[ i ]->alt_of != NULL)
        {
            continue;
        }
        for (ch = 0; ch < grp[ i ]->channels; ch++)
        {
            base = grp[ i ]->base(ch);
            if (base != 0)
            {
                seed_primary(grp[ i ], base);
            }
        }
    }
    for (i = 0; i < n; i++)
    {
        if (grp[ i ]->alt_of == NULL)
        {
            continue;
        }
        for (ch = 0; ch < grp[ i ]->channels; ch++)
        {
            base = grp[ i ]->base(ch);
            if (base != 0)
            {
                seed_alt_view(grp[ i ], base);
            }
        }
    }

    /* 配置寄存器表：由 bootloader/fuse 决定，运行期视为只读 */
    item = (const conf_reg_item_t *)&ls2k1500_conf_reg;
    for (j = 0; j < CONF_REG_ITEM_COUNT; j++, item++)
    {
        sim_cell_t *c = sim_cell(sim_key(TO_UNCAC(item->addr)), 1);
        if (c != NULL)
        {
            c->val      = item->defaultv;
            c->writable = 0;
        }
    }
}

/* ---- 观测接口 ---- */

uint64_t diag_sim_reads(void)
{
    return g_reads;
}

uint64_t diag_sim_writes(void)
{
    return g_writes;
}

uint64_t diag_sim_run_writes(void)
{
    return g_run_writes;
}

uint64_t diag_sim_run_reads(void)
{
    return g_run_reads;
}

void diag_sim_clear_run_counters(void)
{
    g_run_writes = 0;
    g_run_reads  = 0;
}

/* 强行改变寄存器当前值（模拟硬件被外部扰动/位翻转），不受可写位限制 */
void diag_sim_force(uint64_t addr, uint64_t val)
{
    sim_cell_t *c = sim_cell(sim_key(addr), 1);
    if (c != NULL)
    {
        c->val = val;
    }
}

uint64_t diag_sim_val(uint64_t addr)
{
    const sim_cell_t *c = sim_cell(sim_key(addr), 0);
    return (c != NULL) ? c->val : 0;
}

/* ---- 时基 / 临界区 / 日志 ---- */


diag_irq_flags_t diag_port_crit_enter(void)
{
    g_in_crit++;
    return (diag_irq_flags_t)g_in_crit;
}

void diag_port_crit_exit(diag_irq_flags_t flags)
{
    (void)flags;
    if (g_in_crit > 0)
    {
        g_in_crit--;
    }
}

int diag_port_crit_depth(void)
{
    return g_in_crit;
}

static int g_verbose = -1;

void diag_port_log(const char *fmt, va_list ap)
{
    if (g_verbose < 0)
    {
        g_verbose = (getenv("DIAG_VERBOSE") != NULL) ? 1 : 0;
    }
    if (g_verbose)
    {
        vfprintf(stderr, fmt, ap);
    }
}

/* ---- 汇编诊断入口的 C 等价实现 ---- */

uint64_t __gen_reg_diag(void)
{
    diag_sim_burn_us(40); /* 板上量级：几十 us */
    return 0;             /* 主机上由编译器/ABI 保证通用寄存器正确性 */
}

uint64_t __inst_arithmetic(void)
{
    diag_sim_burn_us(180);
    return 0;
}
uint64_t __inst_shift(void)
{
    diag_sim_burn_us(90);
    return 0;
}
uint64_t __inst_bitwise(void)
{
    diag_sim_burn_us(90);
    return 0;
}
uint64_t __inst_branch(void)
{
    diag_sim_burn_us(70);
    return 0;
}
uint64_t __inst_normal_mem_access(void)
{
    diag_sim_burn_us(80);
    return 0;
}
uint64_t __inst_bounds_check_mem_access(void)
{
    diag_sim_burn_us(80);
    return 0;
}
uint64_t __inst_atomic_mem_access(void)
{
    diag_sim_burn_us(120);
    return 0;
}
uint64_t __inst_crc_check(void)
{
    diag_sim_burn_us(40);
    return 0;
}
uint64_t __inst_misc(void)
{
    diag_sim_burn_us(60);
    return 0;
}
uint64_t __inst_float_arithmetic(void)
{
    diag_sim_burn_us(200);
    return 0;
}

/* 与 src/asm/conf_reg_diag.S 等价：逐项按 mask 比对 defaultv */
uint64_t __conf_reg_diag(void)
{
    const conf_reg_item_t *item = (const conf_reg_item_t *)&ls2k1500_conf_reg;
    uint64_t               value;
    uint32_t               i;

    for (i = 0; i < CONF_REG_ITEM_COUNT; i++, item++)
    {
        if (item->need_diag == 0)
        {
            continue;
        }
        value = readq(TO_UNCAC(item->addr));
        if ((value & item->mask) != (item->defaultv & item->mask))
        {
            fprintf(stderr, "[sim] conf reg %s drift: now=0x%lx exp=0x%lx mask=0x%lx\n", item->name, value,
                    item->defaultv, item->mask);
            return 1;
        }
    }
    return 0;
}

/* 与 __update_conf_reg 等价：把实测值写回 defaultv 形成基线 */
uint64_t __update_conf_reg(void)
{
    conf_reg_item_t *item = (conf_reg_item_t *)&ls2k1500_conf_reg;
    uint32_t         i;

    for (i = 0; i < CONF_REG_ITEM_COUNT; i++, item++)
    {
        if (item->need_diag == 0)
        {
            continue;
        }
        item->defaultv = readq(TO_UNCAC(item->addr));
    }
    return 0;
}

/* 调试探针（仅主机模拟） */
uint64_t probe_writable(uint64_t key);
uint64_t probe_view(uint64_t key);
uint64_t probe_writable(uint64_t key)
{
    sim_cell_t *c = sim_cell(sim_key(key), 0);
    return (c != NULL) ? c->writable : (uint64_t)-1;
}
uint64_t probe_view(uint64_t key)
{
    sim_cell_t *c = sim_cell(sim_key(key), 0);
    return (c != NULL) ? c->view_addr : (uint64_t)-1;
}
