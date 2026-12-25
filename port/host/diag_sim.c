/**************************************************************************************************
 * Filename:   diag_sim.c
 * Purpose:    主机模拟端口（DIAG_HOST_SIM）：在没有 LS2K1500 板卡的情况下，用内存单元
 *             模拟芯片寄存器、用回调函数模拟外设数据通路，让整套诊断库能在 PC 上真实跑通。
 *
 * 这个文件解决三个验收问题：
 *   1) 时间片调度是否真的按时间窗推进、一轮能否收尾、有没有超出时间预算；
 *   2) 运行阶段对外设寄存器的写次数是否恒为 0（只读约束）；
 *   3) 上电全范围诊断能否把每一项都跑通，并且注入故障时能报出对应错误。
 *
 * 模拟方式（面向不熟悉硬件的读者）：
 *   - “寄存器”就是一张哈希表里的 64 位单元，每个地址记录当前值与哪些位可写；
 *   - 上电铺设“完美硬件”：按库里的寄存器表把每项的默认值填进去，再按板级配置给
 *     UART、PWM、I2C、GPIO、GMAC、HPET、存储控制器挂上行为模型（见 port/host/sim/）；
 *   - 诊断代码调用 readb/readl/readq 或 writeb/writel/writeq 时，会被转到本文件的
 *     diag_sim_read/diag_sim_write：先查行为模型，再查普通寄存器单元；
 *   - 每次访问都会累加计数并消耗 3 微秒虚拟时间，这样调度器的时间窗检查在主机上
 *     也是真实生效的，而不是永远返回“很快完成”；
 *   - 故障注入通过 diag_sim_fault() 打开某个 SIM_FAULT_* 位，行为模型据此制造异常，
 *     用来证明诊断既能“健康通过”也能“故障报错”。
 *
 * 与板端的差异（为什么不影响验证结论）：
 *   - 主机测试不编译 LoongArch 汇编指令，__inst_* 等入口用 C 空实现并消耗相应虚拟时间；
 *   - 主机用计数器深度模拟“关中断临界区”，不真正屏蔽中断，但会检查进入/退出是否配对；
 *   - PCI 配置地址由 diag_sim_pci_addr() 生成固定且互不重叠的假基址，不做真实 PCIe 枚举。
 * 合同需求:   交付-1/交付-2 的主机验证基础设施：支撑 R2.1~R2.3 寄存器诊断、R3.1 指令
 *             诊断（C 等价）、R5.1 内存诊断以及各项功能级回环/故障注入（G 段测试）。
 *             对照与验收：docs/代码清单.xlsx「需求对照」表
 *
 * 主要函数阅读顺序（建议第一次接触时按此顺序看）：
 *   diag_sim_seed()        铺一块“完美硬件”，所有寄存器和功能模型都回到初始状态；
 *   diag_sim_wire_board()  按板级配置给用到的外设挂行为模型；
 *   diag_sim_read/write()  诊断库所有寄存器访问最终都会走到这里，负责转发和记账；
 *   diag_sim_pci_addr()    生成各 PCI 设备的模拟配置基址，保证互不重叠；
 *   diag_sim_fault/...     故障注入开关，供 G 段测试制造异常；
 *   diag_port_*()          移植层回调的模拟实现（时基、临界区、日志、延时）；
 *   __inst_* / __conf_reg_* 主机上替代 LoongArch 汇编的 C 等价入口。
 *
 * 数据流示意：
 *   diaglib 代码 -> readx/writex 宏 -> DIAG_HOST_SIM 路由 -> diag_sim_read/write
 *      -> 命中行为模型（sim_*.c）则执行外设动态行为
 *      -> 否则操作哈希表里的 64 位寄存器单元，按可写位决定是否接受写入
 *   每次访问同时累加计数、推进 3us 虚拟时钟，供调度器和测试断言使用。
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
#include "diag_sim.h"
#include "sim/sim_dev.h"

/* ---- 寄存器单元模型 ----
 *
 * 用一个固定大小的开放寻址哈希表保存所有模拟寄存器。哈希槽数取 8192（2 的幂），
 * 地址冲突时顺延查找；表很小但足够覆盖本库一帧描述的全部寄存器（约 500 条，
 * 加上每个通道和模式切换视图仍远小于 8192）。主机测试只在单线程下运行，不需要加锁。
 */
#define SIM_SLOTS (8192u)

/*
 * 单个模拟寄存器的状态：
 *   主视图（val）与可写位（writable）对应普通寄存器；
 *   模式切换视图（alt_val/alt_writable）用于同一地址在不同模式寄存器下代表不同含义的寄存器，
 *   例如 CAN 扩展模式、UART 分频窗口。是否进入模式切换视图由 view_addr 指向的模式寄存器
 *   当前值与 mode_mask/mode_val 比较决定。
 */
typedef struct
{
    uint64_t key;        /* 归一化地址（去掉不可缓存段基址） */
    uint64_t view_addr;  /* 模式切换视图的选择寄存器归一化地址，0 = 本单元无模式切换视图 */
    uint64_t val;        /* 主视图当前值 */
    uint64_t writable;   /* 主视图可写位 */
    uint64_t alt_val;    /* 模式切换视图当前值 */
    uint64_t alt_writable;
    uint64_t mode_mask;  /* 命中模式切换视图所需的位条件 */
    uint64_t mode_val;   /* 命中模式切换视图所需的取值 */
    uint8_t  used;
} sim_cell_t;

static sim_cell_t g_cells[ SIM_SLOTS ];

/* ---- 行为模型挂载（数据通路仿真）----
 *
 * 寄存器单元只能回答“该地址当前存着什么”，无法模拟“发一个字节会不会真的收到”、
 * “DMA 描述符写完会不会被硬件回收”等动态行为。因此允许给某个寄存器地址挂一对
 * 读/写回调：命中时由回调产生物理响应；回调内部再通过 diag_sim_cell_read/write_raw
 * 直接操作单元存储，保证“表里的初值与可写位”仍由同一份数据决定，避免两套状态不一致。
 *
 * RAM 区间表用于 DMA 描述符环、报文缓冲等可反复读写的普通内存；只有显式声明为 RAM
 * 的地址在未标 READ_WRITE 时也可整段写入，防止把“普通寄存器”误当成 RAM 随意覆盖。
 */

#define SIM_MAX_HOOKS (96u)
#define SIM_MAX_RAM   (8u)

typedef struct
{
    uint64_t        key; /* 归一化地址，精确匹配 */
    diag_sim_rd_fn  rd;
    diag_sim_wr_fn  wr;
    void           *ctx;
    uint8_t         used;
} sim_hook_t;

typedef struct
{
    uint64_t first; /* 归一化首地址 */
    uint64_t last;  /* 归一化末地址（含） */
    uint8_t  used;
} sim_ram_t;

/*
 * 全局状态：
 *   g_hooks/g_rams：行为模型与 RAM 区间登记表；
 *   g_faults：故障注入位集合（按位或，便于一个测试同时制造多个故障）；
 *   g_reads/g_writes：全程访问计数；g_run_*：进入运行阶段后的计数，其中 g_run_writes
 *   必须始终为 0，用来证明运行期只读约束没有被绕过；
 *   g_now_base：虚拟微秒时钟，所有诊断耗时都以它测量；
 *   g_in_crit：临界区嵌套深度，进入 +1、退出 -1，结束时必须回到 0。
 */
static sim_hook_t g_hooks[ SIM_MAX_HOOKS ];
static sim_ram_t  g_rams[ SIM_MAX_RAM ];
static uint32_t   g_faults;

/*
 * 访问统计与状态变量：
 *   - g_reads/g_writes 每次寄存器访问都累加，用于确认诊断确实访问了硬件；
 *   - g_run_reads/g_run_writes 只在当前阶段为 DIAG_PHASE_RUN 时累加，测试据此断言
 *     “运行阶段零写外设”；
 *   - g_now_base 是虚拟微秒时钟，由访问和延时共同推进，保证诊断耗时是确定性数值；
 *   - g_in_crit 是临界区嵌套深度，进入加一、退出减一，结束时必须归零。
 */
static uint64_t g_reads;
static uint64_t g_writes;
static uint64_t g_run_writes; /* 运行阶段落到硬件模型的写：必须恒为 0 */
static uint64_t g_run_reads;
static uint64_t g_now_base;
static int      g_in_crit;

/*
 * 地址归一化：诊断代码可能用缓存地址（0xa...）或未缓存地址（0x8...）访问同一物理
 * 寄存器，模拟器必须把它们归到同一个单元，否则“写缓存地址、读未缓存地址”会看起来
 * 像两个互不相干的寄存器。这里把最高位清零并做位宽对齐，再作为哈希键。
 */
static uint64_t sim_key(uint64_t addr)
{
    return addr & DIAG_PHYS_MASK;
}

/*
 * 按物理地址查找模拟单元；create!=0 时若不存在则新建一个全 0 单元。
 * 采用线性探查解决哈希冲突；表满且找不到空槽时返回 NULL，由调用方忽略或报错。
 * 查找过程中遇到的第一个空槽会被记住，用于新建；但必须继续扫描完整张表确认
 * 不存在相同地址，才能断定地址不存在并复用空槽。
 * 之所以不能遇到空槽就立刻停止，是因为线性探查下同一地址可能落在空槽之后，
 * 提前停止会重复创建同一个寄存器，导致写一个单元、读另一个单元的假象。
 * 该表容量固定，诊断库寄存器总数远小于槽数，正常运行不会填满；
 * 一旦真的填满，日志会提示并放弃新建，而不是覆盖已有单元造成测试结果失真。
 * 主机测试单线程运行，因此这里不加入锁；若未来并行执行需另行加互斥保护。
 */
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

/*
 * 判断本单元当前处于主视图还是模式切换视图。
 * 模式选择寄存器由 view_addr 指定，其当前值按 mode_mask 取位后若等于 mode_val，
 * 就认为处于模式切换视图。模式选择寄存器本身只在主视图可见：否则诊断“切过去再切回来”
 * 时那次恢复写会落到 alt_val，模型永久停在模式切换视图，主视图的值再也无法还原
 * （表现为运行期基准比对大面积误报）。
 */
static int sim_alt_active(const sim_cell_t *c, uint64_t key)
{
    const sim_cell_t *mode;

    if ((c->view_addr == 0) || (c->view_addr == key))
    {
        return 0;
    }
    /* 找不到模式寄存器时按主视图处理，避免模拟器自己制造异常。 */
    mode = sim_cell(c->view_addr, 0);
    if (mode == NULL)
    {
        return 0;
    }
    /* 只有模式位完全匹配才切换，部分匹配不算，和硬件“模式位组合选择视图”一致。 */
    return ((mode->val & c->mode_mask) == c->mode_val) ? 1 : 0;
}

/*
 * 判断地址是否落在用 diag_sim_ram 注册的内存区间内；区间内未种子过的单元按
 * “可写全 1”处理，模拟一块刚上电、内容未知但可正常读写的普通内存。
 */
static int sim_in_ram(uint64_t key)
{
    uint32_t i;

    for (i = 0; i < SIM_MAX_RAM; i++)
    {
        if (g_rams[ i ].used && (key >= g_rams[ i ].first) && (key <= g_rams[ i ].last))
        {
            return 1;
        }
    }
    return 0;
}

/* 按物理地址精确查找已挂载的行为模型；未找到返回 NULL，调用方回退到普通寄存器单元。 */
static const sim_hook_t *sim_hook_find(uint64_t key)
{
    uint32_t i;

    for (i = 0; i < SIM_MAX_HOOKS; i++)
    {
        if (g_hooks[ i ].used && (g_hooks[ i ].key == key))
        {
            return &g_hooks[ i ];
        }
    }
    return NULL;
}

/*
 * 给指定地址挂行为模型（rd/wr 任一可为 NULL，表示该方向仍走普通寄存器单元）。
 * 同一地址重复挂载会覆盖旧模型，方便同一测试中切换不同外设；表满时打印错误并忽略。
 * addr 会被归一化为物理地址，所以挂载时用缓存地址或非缓存地址效果相同。
 */
void diag_sim_attach(uint64_t addr, diag_sim_rd_fn rd, diag_sim_wr_fn wr, void *ctx)
{
    uint64_t key  = sim_key(addr);
    uint32_t i;

    for (i = 0; i < SIM_MAX_HOOKS; i++)
    {
        if (g_hooks[ i ].used && (g_hooks[ i ].key == key))
        {
            break; /* 同一地址重复挂载：覆盖 */
        }
        if (!g_hooks[ i ].used)
        {
            break;
        }
    }
    if (i >= SIM_MAX_HOOKS)
    {
        fprintf(stderr, "[sim] hook table full\n");
        return;
    }
    g_hooks[ i ].used = 1;
    g_hooks[ i ].key  = key;
    g_hooks[ i ].rd   = rd;
    g_hooks[ i ].wr   = wr;
    g_hooks[ i ].ctx  = ctx;
}

/*
 * 声明一段连续内存为可读写 RAM（用于 DMA 描述符、报文缓冲等）。
 * size=0 按 1 字节处理，区间首尾都转为物理地址保存；表满时打印错误并忽略。
 */
void diag_sim_ram(uint64_t base, uint32_t size)
{
    uint32_t i;

    for (i = 0; i < SIM_MAX_RAM; i++)
    {
        if (!g_rams[ i ].used)
        {
            break;
        }
    }
    if (i >= SIM_MAX_RAM)
    {
        fprintf(stderr, "[sim] ram window table full\n");
        return;
    }
    g_rams[ i ].used  = 1;
    g_rams[ i ].first = sim_key(base);
    g_rams[ i ].last  = sim_key(base) + ((size != 0u) ? (size - 1u) : 0u);
}

/*
 * 模型读写单元存储的直通道：不查行为回调、不计费、不计数，避免模型读自己被挂的地址
 * 造成递归，也避免模型内部访问把时基带偏。只读普通寄存器单元，找不到时按 0 返回。
 */
uint64_t diag_sim_cell_read(uint64_t addr, uint32_t width)
{
    sim_cell_t *c    = sim_cell(sim_key(addr), 0);
    uint64_t    mask = (width >= 8) ? 0xFFFFFFFFFFFFFFFFULL : ((1ULL << (width * 8)) - 1);
    uint64_t    raw  = 0;

    if (c != NULL)
    {
        raw = sim_alt_active(c, sim_key(addr)) ? c->alt_val : c->val;
    }
    return raw & mask;
}

/*
 * 模型内部直写通道：不触发行为回调、不计入访问统计、不推进虚拟时间。
 * 写入时只更新“本次访问宽度 ∩ 可写位”覆盖的位，其余位保持原值；
 * 若当前处于模式切换视图则写 alt_val，否则按 RAM 规则或主视图可写位写入。
 */
void diag_sim_cell_write_raw(uint64_t addr, uint32_t width, uint64_t val)
{
    sim_cell_t *c    = sim_cell(sim_key(addr), 1);
    uint64_t    mask = (width >= 8) ? 0xFFFFFFFFFFFFFFFFULL : ((1ULL << (width * 8)) - 1);

    if (c == NULL)
    {
        return;
    }
    if (sim_alt_active(c, sim_key(addr)))
    {
        c->alt_val = (c->alt_val & ~(c->alt_writable & mask)) | (val & (c->alt_writable & mask));
    }
    else if (sim_in_ram(sim_key(addr)) && (c->writable == 0))
    {
        /* RAM 区间：整字节可写（模型直接落数据，不走"表里是否标 READ_WRITE"的判定） */
        c->val = (c->val & ~mask) | (val & mask);
    }
    else
    {
        c->val = (c->val & ~(c->writable & mask)) | (val & (c->writable & mask));
    }
}

/*
 * 故障注入开关：bit 取 diag_sim.h 里的 SIM_FAULT_* 之一，on=1 打开、0 关闭。
 * 这里只记录故障位，具体制造什么异常由各 sim_*.c 行为模型在访问时读取故障集合决定。
 * 做成按位或集合，可以让测试分别打开/关闭某一项故障，互不影响。
 */
void diag_sim_fault(uint32_t bit, int on)
{
    if (on)
    {
        g_faults |= bit;
    }
    else
    {
        g_faults &= ~bit;
    }
}

/*
 * 返回当前故障位集合；各 sim_*.c 的读回调通过检查其中某一位决定是否制造异常。
 * 测试可以用它确认故障位确实被打开或清理，避免上一条用例的故障残留影响下一条。
 */
uint32_t diag_sim_faulted(void)
{
    return g_faults;
}

/* 一次打开或关闭全部故障位，用于测试结束时统一清理，避免故障残留到下一用例。 */
void diag_sim_fault_all(int on)
{
    g_faults = on ? 0xFFFFFFFFu : 0u;
}

/*
 * 模拟时基：按"模型访问量"计费，而不是每次调用 +1us。
 * 这样一次寄存器级诊断的耗时与其访问条数成正比，调度器的窗口时间窗才会真的生效，
 * 主机上量出来的相对耗时比例也能大致对应板级行为（绝对值当然仍需上板标定）。
 */
#define SIM_US_PER_ACCESS (3u)

/* 返回虚拟微秒时钟。库用它计算时间片耗时和 HPET 频率比对，必须单调不回退。 */
uint64_t diag_port_now_us(void)
{
    return g_now_base;
}

/* 每次寄存器访问都消耗固定 3us 虚拟时间，使时间片耗时与访问次数成正比。 */
static void charge_time(void)
{
    g_now_base += SIM_US_PER_ACCESS;
}

/* 人为把虚拟时钟向前推 us，用于让纯 CPU 诊断项也消耗模拟时间，并验证时间窗超限统计。 */
void diag_sim_burn_us(uint32_t us)
{
    g_now_base += us;
}

/* 移植层 host 延时：直接推进虚拟时钟，不真正睡眠，保证测试快速且可重复。 */
void diag_port_delay_us(uint32_t us)
{
    g_now_base += us;
}

/* 行为模型读取当前虚拟时间，用于计算计数窗口、传输延迟、ECC 错误增长等。 */
uint64_t diag_sim_now(void)
{
    return g_now_base;
}

/*
 * 诊断库读寄存器的统一入口：
 *   1) 统计总读次数并在运行阶段累加 g_run_reads；
 *   2) 消耗 3us 虚拟时间，使时间片耗时与访问量成正比；
 *   3) 若该地址挂了行为模型且模型提供读回调，直接返回模型响应；
 *   4) 否则按物理地址查单元，根据模式切换视图状态返回 val 或 alt_val，并按访问宽度截断。
 * width 是字节数（1/2/4/8），用于模拟硬件总线宽度：读 8 位寄存器时只返回低 8 位。
 * 统计在“查行为模型”之前完成，所以即使访问被模型接走也会计入读次数；
 * 运行阶段的读计数用于证明诊断确实在做只读检查，而不是空转。
 * 返回值的截断规则与硬件一致，高字节读操作不会把相邻寄存器的内容带出来。
 * 所有硬件访问最终汇聚到这里，因此测试只要检查计数就能覆盖整个诊断库的读写行为。
 */
uint64_t diag_sim_read(uint64_t addr, uint32_t width)
{
    uint64_t           key = sim_key(addr);
    const sim_hook_t  *h   = sim_hook_find(key);
    sim_cell_t        *c;
    uint64_t           raw  = 0;
    uint64_t           mask = (width >= 8) ? 0xFFFFFFFFFFFFFFFFULL : ((1ULL << (width * 8)) - 1);

    g_reads++;
    charge_time();
    if (diag_phase() == DIAG_PHASE_RUN)
    {
        g_run_reads++;
    }
    /* 挂了行为模型的地址：由模型给出物理响应（计数、移位、DMA 回填等） */
    if ((h != NULL) && (h->rd != NULL))
    {
        return h->rd(addr, width, h->ctx) & mask;
    }
    c = sim_cell(key, 1);
    if (c != NULL)
    {
        raw = sim_alt_active(c, key) ? c->alt_val : c->val;
    }
    return raw & mask;
}

/*
 * 诊断库写寄存器的统一入口：
 *   1) 统计总写次数；若处于运行阶段则累加 g_run_writes（正常情况下库内写保护会拦截，
 *      这里仍计数是为了在测试里发现绕过保护的违规写）；
 *   2) 消耗虚拟时间；
 *   3) 有写回调则交给模型处理；否则按“访问宽度 ∩ 可写位”修改寄存器，保留不可写位。
 * 注意不能简单写成 val 覆盖整个单元，否则会把只读位或不需要比较的位清零，违背硬件语义。
 */
void diag_sim_write(uint64_t addr, uint32_t width, uint64_t val)
{
    uint64_t          key  = sim_key(addr);
    const sim_hook_t *h    = sim_hook_find(key);
    sim_cell_t       *c;
    uint64_t          mask = (width >= 8) ? 0xFFFFFFFFFFFFFFFFULL : ((1ULL << (width * 8)) - 1);

    g_writes++;
    charge_time();
    if (diag_phase() == DIAG_PHASE_RUN)
    {
        g_run_writes++; /* 只有绕过库内写保护才会累加到这里，sample 以此断言 */
    }
    if ((h != NULL) && (h->wr != NULL))
    {
        h->wr(addr, width, val & mask, h->ctx);
        return;
    }
    c = sim_cell(key, 1);
    if (c != NULL)
    {
        /* 只更新"本次访问宽度 ∩ 该寄存器可写位"覆盖到的位，其余位保持原值。
           注意不能写成 (val & ~mask)：那会把不可写位清零，与硬件语义相反。 */
        if (sim_alt_active(c, key))
        {
            uint64_t wmask = c->alt_writable & mask;
            c->alt_val = (c->alt_val & ~wmask) | (val & wmask);
        }
        else if (sim_in_ram(key) && (c->writable == 0))
        {
            c->val = (c->val & ~mask) | (val & mask); /* RAM 区间：整字节可写 */
        }
        else
        {
            uint64_t wmask = c->writable & mask;
            c->val = (c->val & ~wmask) | (val & wmask);
        }
    }
}

/*
 * 2K1500 的 PCIe 配置空间基址：模拟环境给一套稳定且互不重叠的假基址。
 * 地址布局：0x20000000 + dev*16MB + func*1MB，再转成非缓存访问地址。
 * 每个 device 留 16MB、每个 function 留 1MB，够容纳各表内最大偏移
 * （南桥 GPIO 在 PCI(2,0)+0x60000，HPET 在 +0x40000，PWM 在 +0x20000+ch<<8）。
 * 间距若小于表内偏移跨度，不同设备的寄存器会在扁平地址模型里互相踩到；
 * dev 最大约 30、func 最多 1，实际占用范围约 0x20000000~0x22000000，互不冲突。
 * 这里只生成地址、不操作真实 PCIe 配置空间，因此不需要做设备枚举。
 */
uint64_t diag_sim_pci_addr(uint32_t dev, uint32_t func)
{
    return TO_UNCAC(0x20000000ULL + (((uint64_t)dev) << 24) + (((uint64_t)func) << 20));
}

/* ---- 用库里的描述表建立"完美硬件" ---- */

/*
 * 计算一个寄存器单元允许写入的位：
 *   - 标了 KEEP_RO（保持只读，运行期不恢复）的项完全不可写；
 *   - 只有 READ_WRITE 项可按 mask 写入；仅标 READ_ONLY 的项不可写；
 *   - 未标 READ_WRITE 的普通状态/只读寄存器写入无效，模型天然复现硬件只读语义。
 * 返回值直接作为单元的 writable 位图，写操作时与访问宽度取交集。
 */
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

/*
 * 为模式切换视图（同一地址随模式位切换语义的寄存器组）铺设初始值。
 * 先从主寄存器组（alt_of 指向）找到同地址单元，再把模式切换视图的默认值、可写位和
 * 切换条件写入：view_addr 是模式寄存器地址，mode_mask/mode_val 决定何时启用模式切换视图。
 * 最后强制把模式寄存器对应位设为可写，否则诊断无法切入模式切换视图做自检。
 */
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

/*
 * 为主寄存器组每个通道铺设“完美硬件”初值：
 * 地址 = 通道基址 + 寄存器偏移，值取表内 defaultv，可写位由 cell_writable 按标志计算。
 * 通道基址返回 0 表示该通道不存在，调用方会跳过，不会误建 0 地址寄存器。
 */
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

/*
 * 在 diag_init() 之前调用：把所有模拟状态恢复成“刚上电且硬件完好的状态”。
 * 步骤：
 *   1) 清空哈希表、行为模型表、RAM 区间、计数器和故障注入位，并复位各行为模型；
 *   2) 先铺主视图，再铺模式切换视图（模式切换视图需要引用主组确定地址，顺序不能颠倒）；
 *   3) 最后按芯片顶层配置寄存器表铺设 44 项配置寄存器，可写位设为 0（运行期只读）。
 * 每次测试开始前调用一次，避免上一轮故障注入或寄存器改写残留影响下一轮。
 */
void diag_sim_seed(void)
{
    const diag_reg_group_t *const *grp;
    const conf_reg_item_t  *item;
    uint32_t                n = 0, i, j;
    uint64_t                ch, base;

    memset(g_cells, 0, sizeof(g_cells));
    memset(g_hooks, 0, sizeof(g_hooks));
    memset(g_rams, 0, sizeof(g_rams));
    g_faults                                        = 0;
    g_reads = g_writes = g_run_writes = g_run_reads = 0;
    g_in_crit                                         = 0;
    sim_models_reset();

    grp = diag_reg_groups(&n);

    /* 先铺主视图，再挂模式切换视图，顺序不能颠倒 */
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

/*
 * ---- 观测接口：供测试断言和主机应用打印使用，均只读不修改模拟状态 ----
 * 以下四个接口分别返回总读/总写/运行期读/运行期写次数：
 *   diag_sim_reads()      全阶段累计读次数，证明诊断确实访问过硬件；
 *   diag_sim_writes()     全阶段累计写次数，用于确认上电写型自检发生过；
 *   diag_sim_run_reads()  运行阶段读次数，证明周期诊断在持续巡检；
 *   diag_sim_run_writes() 运行阶段写次数，必须恒为 0，是只读约束的关键证据。
 * 清零由 diag_sim_clear_run_counters() 单独负责，
 * 这样测试可以在不同阶段分别读取累计值，而不会把上电阶段与运行阶段混在一起。
 */
/* 返回全阶段累计读次数。 */
uint64_t diag_sim_reads(void)
{
    return g_reads;
}

/* 返回全阶段累计写次数。 */
uint64_t diag_sim_writes(void)
{
    return g_writes;
}

/* 返回运行阶段累计写次数，正常必须为 0。 */
uint64_t diag_sim_run_writes(void)
{
    return g_run_writes;
}

/* 返回运行阶段累计读次数。 */
uint64_t diag_sim_run_reads(void)
{
    return g_run_reads;
}

/*
 * 清空运行阶段计数：在调用 diag_boot_diag() 之后、开始周期诊断之前调用，
 * 这样后续统计到的 run_reads/run_writes 只属于运行阶段，不受上电阶段影响。
 */
void diag_sim_clear_run_counters(void)
{
    g_run_writes = 0;
    g_run_reads  = 0;
}

/* 强行写入模拟单元当前值：用于测试“运行中寄存器被外部篡改”，会覆盖可写位限制；
   它不走 diag_sim_write，所以不会计入访问统计，也不检查运行阶段写保护。 */
void diag_sim_force(uint64_t addr, uint64_t val)
{
    sim_cell_t *c = sim_cell(sim_key(addr), 1);
    if (c != NULL)
    {
        c->val = val;
    }
}

/* 直接读取模拟单元主视图当前值，不触发行为模型、不计时、不计数，供测试断言使用。 */
uint64_t diag_sim_val(uint64_t addr)
{
    const sim_cell_t *c = sim_cell(sim_key(addr), 0);
    return (c != NULL) ? c->val : 0;
}

/* ---- 按板级配置挂载行为模型 ---- */

/*
 * 复位全部行为模型：每个 sim_*.c 提供自己的 reset，清空模型内部状态（计数器、
 * 环回缓冲、FIFO 等）。diag_sim_seed() 调用它，保证重新铺设硬件时状态干净。
 */
void sim_models_reset(void)
{
    sim_uart_reset();
    sim_pwm_reset();
    sim_i2c_reset();
    sim_gpio_reset();
    sim_gmac_reset();
    sim_hpet_reset();
    sim_memc_reset();
    sim_media_models_reset();
}

/*
 * 按板级配置挂载行为模型：板级配置里每一项“硬件前提”（PWM 回环对、UART 模式、
 * I2C 从设备、GPIO 引脚对、GMAC 回环、HPET 比对、DDR ECC）都需要对应的模拟模型，
 * 否则功能级诊断会因为模型未就绪而跳过。各 sim_*_attach() 只挂配置中确实出现的通道，
 * 未出现的通道保持普通寄存器语义，仍然可以完成读写和初值检查。
 * 因此同一份回归测试可以通过修改板级配置，覆盖“外设齐全”和“部分缺失”两类板卡。
 * 调用顺序很关键：必须在 diag_sim_seed() 铺完寄存器初值之后、diag_init() 建表之前调用，
 * 否则模型挂载会被 seed 清掉，或 ready() 检查时看不到对应的行为模型。
 * 这里不直接访问硬件，只登记回调，所以可以对多块不同板卡反复调用。
 * 挂载失败（钩子表满）时模型内部会打印错误，测试可据此发现模拟器配置问题。
 */
void diag_sim_wire_board(const diag_board_conf_t *board)
{
    if (board == NULL)
    {
        return;
    }
    sim_uart_attach(board);
    sim_pwm_attach(board);
    sim_i2c_attach(board);
    sim_gpio_attach(board);
    sim_gmac_attach(board);
    sim_hpet_attach(board);
    sim_memc_attach(board);
}

/* ---- 时基 / 临界区 / 日志 ---- */


/*
 * 临界区模拟：只维护嵌套深度，不真正屏蔽主机中断。
 * 测试结束时 diag_port_crit_depth() 必须回到 0，用来发现“进入后漏掉退出”的缺陷。
 */
diag_irq_flags_t diag_port_crit_enter(void)
{
    g_in_crit++;
    return (diag_irq_flags_t)g_in_crit;
}

/* 退出临界区：只把嵌套深度减一，最低保持在 0；flags 仅保留接口一致性。
   深度不归零说明某个诊断项进入后漏了退出，测试会据此报错。 */
void diag_port_crit_exit(diag_irq_flags_t flags)
{
    (void)flags;
    if (g_in_crit > 0)
    {
        g_in_crit--;
    }
}

/* 查询当前临界区嵌套深度；正常所有诊断结束后必须为 0。 */
int diag_port_crit_depth(void)
{
    return g_in_crit;
}

/*
 * 日志输出：默认静默，只有设置环境变量 DIAG_VERBOSE 时才把库内错误日志打到 stderr。
 * 用 -1 表示“尚未读取环境变量”，第一次调用后缓存结果，避免每次打印都查环境。
 */
static int g_verbose = -1;

/* 库内日志出口：DIAG_VERBOSE 未设置时完全静默，避免测试输出被正常流程日志淹没。 */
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

/* ---- 汇编诊断入口的 C 等价实现 ----
 *
 * 主机测试不编译 src/asm/ 目录下的汇编文件（LoongArch 指令在 x86 主机上无法执行），所以这里提供
 * 同名 C 函数：只消耗与板端量级相近的虚拟时间并返回 0（成功）。它验证的是调度器
 * 如何为这些诊断项分配时间窗，而不是指令本身的正确性；指令正确性必须在目标板验证。
 */

/* 通用寄存器回环诊断：板上几十 us，主机直接按 ABI 认为正确并消耗同等时间。 */
uint64_t __gen_reg_diag(void)
{
    diag_sim_burn_us(40); /* 板上量级：几十 us */
    return 0;             /* 主机上由编译器/ABI 保证通用寄存器正确性 */
}

/* 算术类指令诊断：主机不执行真实指令，只消耗与板端相近的虚拟时间。 */
uint64_t __inst_arithmetic(void)
{
    diag_sim_burn_us(180);
    return 0;
}
/* 移位类指令诊断：只用于让调度器测量本类耗时，不执行真实移位指令。 */
uint64_t __inst_shift(void)
{
    diag_sim_burn_us(90);
    return 0;
}
/* 位运算类指令诊断：同上，仅消耗模拟时间。 */
uint64_t __inst_bitwise(void)
{
    diag_sim_burn_us(90);
    return 0;
}
/* 分支/跳转类指令诊断：主机上无法执行目标指令，返回成功并计费。 */
uint64_t __inst_branch(void)
{
    diag_sim_burn_us(70);
    return 0;
}
/* 普通访存指令诊断：测试 ld/st 等指令在板端的正确性，主机仅占时间片。 */
uint64_t __inst_normal_mem_access(void)
{
    diag_sim_burn_us(80);
    return 0;
}
/* 边界检查访存指令诊断（ldgt/ldle/stgt/stle）：主机仅计费。 */
uint64_t __inst_bounds_check_mem_access(void)
{
    diag_sim_burn_us(80);
    return 0;
}
/* 原子访存（ll/sc）与原子运算指令诊断：主机返回成功并计费。 */
uint64_t __inst_atomic_mem_access(void)
{
    diag_sim_burn_us(120);
    return 0;
}
/* CRC 指令诊断：板端验证 crc/crcc 指令结果，主机仅计费。 */
uint64_t __inst_crc_check(void)
{
    diag_sim_burn_us(40);
    return 0;
}
/* 杂项指令（rdtime/cpucfg 等）诊断：主机仅计费。 */
uint64_t __inst_misc(void)
{
    diag_sim_burn_us(60);
    return 0;
}
/* 浮点算术/比较/转换指令诊断：主机仅计费，真实验证在目标板完成。 */
uint64_t __inst_float_arithmetic(void)
{
    diag_sim_burn_us(200);
    return 0;
}

/*
 * 与 src/asm/conf_reg_diag.S 等价：逐项按 mask 比对 defaultv。
 * 跳过 need_diag=0 的项；任一项需要比较的位不一致就打印地址/期望值并返回 1（失败），
 * 全部一致返回 0。它在主机上替代汇编实现，供配置寄存器诊断路径完整跑通。
 */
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

/*
 * 与 src/asm/conf_reg_diag.S 的 __update_conf_reg 等价：
 * 纯读地把当前实测值写入每项的 defaultv，形成后续比对的基准。
 * 只在 BOOT 阶段最开始执行一次，保证默认值与实际板级配置一致。
 * 因为只读采样、不修改任何配置寄存器，所以不会影响后续寄存器诊断的初值。
 */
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

/*
 * 调试探针：给测试代码查询某地址的可写位图和模式切换视图模式寄存器地址。
 * 未种子过的地址返回 (uint64_t)-1；它们不改变任何状态，也不计入访问统计。
 * 这类接口只供主机回归测试使用，目标机静态库不会编译 port/host 下的文件，
 * 因此不会增加板端代码体积，也不会出现在交付的头文件接口中。
 */
uint64_t probe_writable(uint64_t key);
uint64_t probe_view(uint64_t key);
/* 返回某地址的可写位图，测试用来确认寄存器表里的 READ_WRITE/只读标志被正确铺设。 */
uint64_t probe_writable(uint64_t key)
{
    sim_cell_t *c = sim_cell(sim_key(key), 0);
    return (c != NULL) ? c->writable : (uint64_t)-1;
}
/* 返回某地址的模式切换视图模式寄存器地址，0 表示该地址不属于任何模式切换视图。 */
uint64_t probe_view(uint64_t key)
{
    sim_cell_t *c = sim_cell(sim_key(key), 0);
    return (c != NULL) ? c->view_addr : (uint64_t)-1;
}
