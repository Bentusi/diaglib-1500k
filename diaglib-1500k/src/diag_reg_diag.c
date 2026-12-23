/**************************************************************************************************
 * Filename:   diag_reg_diag.c
 * Purpose:    寄存器级诊断引擎：按描述表对一组寄存器执行初值比对 / 写模板回读 / 只读位校验 /
 *             周期基准比对，并把判定结果归一成该外设的错误码。
 *             引擎不认得任何具体外设——外设的表、基址、入口都在 src/periph/ 下各自的文件里。
 *
 * 需求牵引（R2.1 寄存器复位值自检、R2.2 寄存器读写配置自检、R2.3 运行期周期基准比对）：
 *   - R2.1 关注“芯片复位后寄存器是不是手册写的默认值”，对应 INIT_VALUE 检查：读回值
 *     与描述表中的 defaultv 按 mask 比较，不一致报初值错误；
 *   - R2.2 关注“寄存器能否按预期写进去、只读位是否真的写不动”，对应 READ_WRITE 与
 *     READ_ONLY 检查：写入 0x5555.../0xAAAA... 两个互补模板并回读，再恢复原值；
 *   - R2.3 关注“运行过程中寄存器有没有被异常改写或发生位翻转”，对应 CYCLE_READ：
 *     上电时只读采集一份基准，运行期每次只读回读并与基准的 mask 位比较，不写任何寄存器。
 *   所有外设文件（src/periph/ 目录下所有 C 文件）共用本引擎，只是各自的寄存器表、基地址换算和错误码不同；
 *   这样寄存器检查规则只需要维护一份，新增外设时只填表，不改判定逻辑。
 *
 * 为什么每一步都要先保存原值、再恢复，并且只比较约定的位：
 *   - 上电阶段即使允许写模板，也可能面对业务已经配置过的寄存器（或复位默认值）；
 *     诊断结束后必须恢复原值，避免诊断库改变硬件行为；
 *   - 有些寄存器只有部分位可写，或保留位读回值固定；用 mask 只比较“真正关心的位”，
 *     既不会因为保留位/只读位误报，也不会因为写模板破坏其他位；
 *   - 写模板前先无条件保存 orig，即使表项标了 READ_WRITE 但没标 INIT_VALUE，也能正确恢复；
 *   - 只读检查同样是写一个模板后看原值有没有变，变了就说明“只读保护失效”。
 *
 * 阶段与运行限制：
 *   - BOOT 阶段：允许写模板和恢复写入，但所有写都经过 diag_io.h 的写保护和计数；
 *   - RUN 阶段：只执行带 CYCLE_READ 标记的条目，且只调用读函数；即使表里误标了写类
 *     标记也会被这里忽略，从引擎层面保证运行期零外设写；
 *   - 未与手册核对（UNCONFIRMED）或 need_diag=0 的条目一律跳过，宁可少查也不拿
 *     不确定的偏移去访问硬件；
 *   - 位宽只支持 8/16/32/64 位，其他值记 ERR_TYPE_BIT_WIDTH，不尝试访问。
 *
 * 术语说明：
 *   - mask（比较位）：一串二进制位，1 表示该位参与比较，0 表示忽略；
 *   - 模板值（DIAG_TEMPLATE0/1）：交替的 0x55/0xAA 模式，能同时暴露相邻位短路、
 *     位粘死等问题；
 *   - 基准：上电时读到的健康值，运行期拿当前值跟它比，用来发现漂移。
 *
 * Phase:      DIAG_PHASE_BOOT 允许模板写（写后必恢复）；DIAG_PHASE_RUN 只做 CYCLE_READ 比对。
 * 合同需求:   R2.1 寄存器复位值自检、R2.2 寄存器读写配置自检、R2.3 运行期周期基准比对（所有 periph 表共用本引擎）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "peripheral_reg.h"
#include "diag_groups.h"
#include "errno_diag.h"
#include "diag_io.h"
#include "diag_internal.h"
#include <stddef.h>

/* ---- 宽度化读写：让 peripheral_diag 不再按位宽展开四份近似代码 ----
 * 硬件寄存器有 8/16/32/64 位四种宽度，必须用对应宽度的读写指令，不能用 32 位访问
 * 16 位寄存器，否则可能触发总线错误或读写到相邻寄存器。这里集中做一次分派：
 * width 是字节数（1/2/4/8），由 width_of_bits 根据 bitwidth 换算得到。
 */

/* 按字节宽度读寄存器：8/4/2 字节走 readq/readl/readw，其余按 1 字节处理。 */
static uint64_t reg_read_at(uint64_t addr, uint32_t width)
{
    if (width == 8)
        return readq(addr);
    if (width == 4)
        return readl(addr);
    if (width == 2)
        return readw(addr);
    return readb(addr);
}

/*
 * 按字节宽度写寄存器。注意：写操作最终会经过 diag_io.h 的写保护入口，
 * 运行期调用会被拦截并计数，所以不要在 RUN 阶段调用本函数。
 */
static void reg_write_at(uint64_t addr, uint32_t width, uint64_t val)
{
    if (width == 8)
        writeq(val, addr);
    else if (width == 4)
        writel(val, addr);
    else if (width == 2)
        writew(val, addr);
    else
        writeb(val, addr);
}

/* 把描述表里的位宽（8/16/32/64 位）换算成字节宽度；不支持的值返回 -1。 */
static int width_of_bits(uint32_t bitwidth, uint32_t *width)
{
    switch (bitwidth)
    {
        case 64: *width = 8; return 0;
        case 32: *width = 4; return 0;
        case 16: *width = 2; return 0;
        case 8:  *width = 1; return 0;
        default: return -1;
    }
}

/* ---- 周期基准的按地址存储 ----
 * 一张描述表被该组的全部通道共用（如 uart 11 通道同用 uart_reg），基准若写进
 * 表项自身的 value 字段，多通道会互相覆盖（2026-12 板端首测实锤：uart0 IER 拿
 * uart10 的基准做比较，每轮误报）。这里改以寄存器绝对地址为键，在固定容量的
 * 槽表里按通道各存一份；槽表只在上电采集时写入，运行期只查不写。
 * 地址经 TO_UNCAC 变换后恒非 0，用 0 表示空槽。找不到基准 = 该项尚未采集，
 * 跳过比对（宁可少查，不拿别的通道的值误判）。
 */
#define REG_BASELINE_SLOTS (1024) /* 覆盖 23 组全部 CYCLE_READ 行 × 各通道数，留约 4 倍余量 */

typedef struct
{
    uint64_t addr; /* 0 = 空槽 */
    uint64_t val;
} reg_baseline_t;

static reg_baseline_t g_reg_baselines[ REG_BASELINE_SLOTS ];

static uint32_t reg_baseline_slot(uint64_t addr)
{
    uint64_t h = (addr >> 4) ^ (addr >> 28);
    return (uint32_t)(h & (REG_BASELINE_SLOTS - 1));
}

/* 写入/覆盖某地址的基准；槽位线性探测，表满时记日志放弃（不应发生，容量按 4 倍余量取）。 */
static void reg_baseline_put(uint64_t addr, uint64_t val)
{
    uint32_t i = reg_baseline_slot(addr);

    for (uint32_t n = 0; n < REG_BASELINE_SLOTS; n++)
    {
        reg_baseline_t *e = &g_reg_baselines[ (i + n) & (REG_BASELINE_SLOTS - 1) ];
        if ((e->addr == 0) || (e->addr == addr))
        {
            e->addr = addr;
            e->val  = val;
            return;
        }
    }
    DIAG_LOG("diag: baseline table full, addr=0x%lx dropped\r\n", addr);
}

/* 查某地址的基准；返回 0 表示没有采集过。 */
static int reg_baseline_get(uint64_t addr, uint64_t *val)
{
    uint32_t i = reg_baseline_slot(addr);

    for (uint32_t n = 0; n < REG_BASELINE_SLOTS; n++)
    {
        const reg_baseline_t *e = &g_reg_baselines[ (i + n) & (REG_BASELINE_SLOTS - 1) ];
        if (e->addr == 0)
        {
            return 0;
        }
        if (e->addr == addr)
        {
            *val = e->val;
            return 1;
        }
    }
    return 0;
}

/* ---- 寄存器级诊断 ---- */

/**
 * 按表诊断一组寄存器。
 *
 * 参数：base_addr 是该组在总线上的基地址（已按通道换算好）；reg_set/reg_cnt 是
 * 寄存器描述表及条数；phase 决定执行只读周期比对还是上电全量检查。
 * 返回值：0 表示全部通过；非 0 是 ERR_TYPE_* 位组合，由 diag_map_reg_err 归一成
 * 具体外设的错误码；多个错误可同时置位，便于一次诊断拿到多类问题。
 *
 * 与旧实现的三处行为差异（均为收紧，不改判定口径）：
 *   1) 阶段由入参决定。RUN 阶段仅比对 CYCLE_READ，表里误标的写类位一律忽略；
 *   2) 进入写分支前无条件先保存原值，修掉"表项标了 READ_WRITE 却没标 INIT_VALUE 时，
 *      恢复写入的是未初始化的 value（实为上一个寄存器读到的值）"这一隐患；
 *   3) 读写诊断的两个模板由"都不符才算错"（&&）改为"任一不符即算错"（||），
 *      原写法下只要有一个方向写通就漏判 stuck 故障。
 */
int peripheral_diag(uint64_t base_addr, reg_t *reg_set, uint32_t reg_cnt, diag_phase_t phase)
{
    reg_t   *reg;
    int      diag = 0;
    uint32_t width;
    uint64_t orig, v1, v2, v3, v4;
    int      rw_en, ro_en;

    for (uint32_t i = 0; i < reg_cnt; i++)
    {
        reg = &reg_set[ i ];

        /*
         * 未与手册核对的表项一律不碰：既不比初值也不写模板，避免拿猜测的偏移去访问
         * 硬件导致总线异常或误改其他寄存器。need_diag=0 通常是预留/禁用条目。
         */
        if ((reg->need_diag == 0) || IS_UNCONFIRMED(reg))
        {
            continue;
        }

        /* 位宽不在支持范围时记录类型错误并跳过该条，不影响其余寄存器继续检查。 */
        if (width_of_bits(reg->bitwidth, &width) != 0)
        {
            DIAG_LOG("diag: %s bit width %u invalid\r\n", reg->name, reg->bitwidth);
            diag |= ERR_TYPE_BIT_WIDTH;
            continue;
        }

        if (phase == DIAG_PHASE_RUN)
        {
            /*
             * 运行阶段：唯一允许的项是“与基准比对”，全程只读。
             * 只有标了 CYCLE_READ 的条目才检查；用 mask 过滤掉不关心/易变位，
             * 比较对象是上电时按寄存器地址采集的基准（多通道各存各的）。
             */
            if (!NEED_CYCLE_READ_DIAG(reg))
            {
                continue;
            }
            {
                uint64_t vbase = 0;
                uint64_t addr  = base_addr + reg->addr;

                if (reg_baseline_get(addr, &vbase) == 0)
                {
                    continue; /* 没采过基准：不参与比对，避免拿表初始值误判 */
                }
                /* 只读一次并立即比对，不触发任何写操作。 */
                v3 = reg_read_at(addr, width);
                if ((v3 & reg->mask) != (vbase & reg->mask))
                {
                    DIAG_LOG("diag: %s cycle read mismatch addr=0x%lx now=0x%lx base=0x%lx mask=0x%lx\r\n", reg->name,
                             addr, v3, vbase, reg->mask);
                    diag |= ERR_TYPE_CYCLE_READ;
                }
            }
            continue;
        }

        /* ---- 以下为上电阶段 ----
         * 上电阶段可以写模板，但每个写分支结束后都必须恢复原值。
         */

        /* 先保存原值：任何写分支都要能用它恢复，不能等决定要写时才读。 */
        orig = reg_read_at(base_addr + reg->addr, width);

        /*
         * R2.1 复位值检查：只比较 mask 覆盖的位。如果条目同时允许写模板，
         * 这里会在写之前先判定，保证拿到的是诊断前（复位/业务初值）的真实状态。
         */
        if (NEED_INIT_VALUE_DIAG(reg) && ((orig & reg->mask) != (reg->defaultv & reg->mask)))
        {
            DIAG_LOG("diag: %s init value mismatch, now=0x%lx exp=0x%lx mask=0x%lx\r\n", reg->name, orig,
                     reg->defaultv, reg->mask);
            diag |= ERR_TYPE_INIT_VALUE;
        }

        /*
         * KEEP_RO 表示该寄存器/位段必须保持只读或由业务独占，即便描述表误标了写类
         * 标记也不执行写测试，避免破坏正在运行的外设配置。
         */
        rw_en = NEED_READ_WRITE_DIAG(reg) && !IS_KEEP_RO(reg);
        ro_en = NEED_READ_ONLY_DIAG(reg) && !IS_KEEP_RO(reg);

        /*
         * R2.2 读写检查：先写 0x55 模板并回读，再写 0xAA 模板并回读；两次都只需
         * 在被检查位段内与期望一致。任一方向不符即判失败（用 || 而不是 &&），
         * 防止只有一个方向能写通时把故障漏掉。
         * 写的时候把模板与 mask 相与，保证不动 mask 之外的位。
         */
        if (rw_en)
        {
            reg_write_at(base_addr + reg->addr, width, DIAG_TEMPLATE0 & reg->mask);
            v1 = reg_read_at(base_addr + reg->addr, width);
            reg_write_at(base_addr + reg->addr, width, DIAG_TEMPLATE1 & reg->mask);
            v2 = reg_read_at(base_addr + reg->addr, width);
            if (((v1 & reg->mask) != (DIAG_TEMPLATE0 & reg->mask)) ||
                ((v2 & reg->mask) != (DIAG_TEMPLATE1 & reg->mask)))
            {
                DIAG_LOG("diag: %s read/write failed addr=0x%lx v1=0x%lx exp1=0x%lx v2=0x%lx exp2=0x%lx mask=0x%lx\r\n",
                         reg->name, base_addr + reg->addr, v1, DIAG_TEMPLATE0 & reg->mask, v2, DIAG_TEMPLATE1 & reg->mask,
                         reg->mask);
                diag |= ERR_TYPE_READ_WRITE;
            }
        }

        /*
         * 只读检查：对声明为只读的位段写一个模板，再读回；如果“原值”被改写了，
         * 说明只读保护失效，记为读写错误。比较仍只比较 mask 覆盖的位。
         */
        if (ro_en)
        {
            reg_write_at(base_addr + reg->addr, width, DIAG_TEMPLATE0 & reg->mask);
            v4 = reg_read_at(base_addr + reg->addr, width);
            if ((orig & reg->mask) != (v4 & reg->mask))
            {
                DIAG_LOG("diag: %s read-only violated addr=0x%lx orig=0x%lx after_wr=0x%lx mask=0x%lx\r\n", reg->name,
                         base_addr + reg->addr, orig, v4, reg->mask);
                diag |= ERR_TYPE_READ_WRITE;
            }
        }

        /*
         * 无论上面判定结果如何，都把原值写回去。这是上电诊断能“安全运行”的关键：
         * 即使某个检查失败，也不能把模板值留在硬件寄存器里影响后续业务启动。
         * 只有真的执行过写测试（rw_en 或 ro_en）才需要恢复，未写过就不必多写一次。
         */
        if (rw_en || ro_en)
        {
            reg_write_at(base_addr + reg->addr, width, orig);
        }
    }

    return diag;
}

/* ---- 周期基准 ---- */

/*
 * 采集一组寄存器的周期比对基准：只读 CYCLE_READ 且已确认的条目，把当前读回值按
 * 寄存器绝对地址写入槽表（一张表多通道共用时各通道互不覆盖）。reg->value 同步
 * 更新仅供单通道组调试查看，运行期比对一律走槽表。未标 CYCLE_READ 的条目不采，
 * 避免把没用的值写进表里；位宽非法时记 ERR_TYPE_BIT_WIDTH 并继续其余条目。
 * 本函数完全只读，不改变外设状态；返回 0 或位宽错误码。
 */
int diag_reg_baseline_capture(uint64_t base_addr, reg_t *reg_set, uint32_t reg_cnt)
{
    reg_t   *reg;
    int      diag = 0;
    uint32_t width;

    for (uint32_t i = 0; i < reg_cnt; i++)
    {
        reg = &reg_set[ i ];
        if (!NEED_CYCLE_READ_DIAG(reg) || IS_UNCONFIRMED(reg))
        {
            continue; /* 非周期比对项不存基准，避免把未初始化值写进表里 */
        }
        if (width_of_bits(reg->bitwidth, &width) != 0)
        {
            diag |= ERR_TYPE_BIT_WIDTH;
            continue;
        }
        /* 按地址记运行期基准；之后 peripheral_diag 的 CYCLE_READ 分支按同一地址查槽比较。 */
        reg->value = reg_read_at(base_addr + reg->addr, width);
        reg_baseline_put(base_addr + reg->addr, reg->value);
    }

    return diag;
}

/*
 * 采集所有已注册外设组、所有通道的基准：遍历组注册表，跳过 base(ch)==0 的
 * 未实现/不存在通道；对每个有效通道调用单组采集。任何一个组出现位宽错误都会
 * 汇总返回 ERR_BIT_WIDTH，但不会中断后续组（尽可能一次采集完）。
 * 该函数只读，通常在调度表的 reg_baseline 时间片中先于所有写型检查执行。
 */
int diag_reg_baseline_capture_all(void)
{
    const diag_reg_group_t *const *grp;
    uint32_t                 n = 0, i;
    uint64_t                 ch, base;
    int                      err = 0;

    grp = diag_reg_groups(&n);
    for (i = 0; i < n; i++)
    {
        for (ch = 0; ch < grp[ i ]->channels; ch++)
        {
            base = grp[ i ]->base(ch);
            if (base == 0)
            {
                continue;
            }
            if (diag_reg_baseline_capture(base, grp[ i ]->regs, grp[ i ]->reg_cnt) != 0)
            {
                err = ERR_BIT_WIDTH;
            }
        }
    }

    return err;
}

/* ---- 错误码归一：各外设文件的 diag_xxx_reg() 入口共用 ----
 * 引擎只返回内部位标志，外设文件通过本函数把位标志翻译成业务可见的具体错误码。
 * 优先级：初值错误 > 读写/只读错误 > 周期基准漂移 > 位宽定义错误 > 正常。
 * 为什么初值优先：复位值不对通常是最根本的问题，先报它便于定位；
 * 为什么 CYCLE_READ 也映射到 err_wr：R2.3 周期漂移本质上也是寄存器内容与基准
 * 不一致，复用同一类错误码可减少业务侧错误码分支，同时在日志里能区分具体原因。
 */

/* ret 为 peripheral_diag 的位图结果，err_init/err_wr 为该外设定义的错误码。 */
int diag_map_reg_err(int ret, int err_init, int err_wr)
{
    if (ret & ERR_TYPE_INIT_VALUE)
    {
        return err_init;
    }
    if (ret & ERR_TYPE_READ_WRITE)
    {
        return err_wr;
    }
    /* 旧实现完全没有映射 CYCLE_READ 位，周期诊断即使检出基准漂移也上报 0；此处补上 */
    if (ret & ERR_TYPE_CYCLE_READ)
    {
        return err_wr;
    }
    if (ret & ERR_TYPE_BIT_WIDTH)
    {
        return ERR_BIT_WIDTH;
    }
    return 0;
}
