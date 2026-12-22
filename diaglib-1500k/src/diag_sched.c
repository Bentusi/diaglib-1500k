/**************************************************************************************************
 * Filename:   diag_sched.c
 * Purpose:    diaglib-1500k 的状态机与时间片调度器 —— 本库相对原 src/diag 的核心增量。
 *
 *             要解决的问题：
 *             1) 原工程把"上电全诊断"和"周期诊断"塞在同一组入口里，靠调用顺序隐式决定行为：
 *                diagIntfSaveDevRegInit() 把文件内全局 start_cycle_read 置 1，之后的
 *                diagIntfDevReg() 才退化成只读比对。一旦漏调快照，周期诊断就会往正在被
 *                业务使用的外设寄存器里写 0x5555/0xaaaa 模板。这里把阶段变成显式状态。
 *             2) 原 diagHardwareCycle() 只有两档，且步长悬殊：第 0 步一次性跑完
 *                通用寄存器 + 10 类指令 + 44 项配置寄存器 + 40 个外设寄存器组，
 *                第 1 步跑 512B RAM。前者是单个时间片的数十倍，而主控周期 15ms 内
 *                任务已用掉约 9ms（见 docs/调试记录.md 的周期耗时实测），必须按项切细，
 *                并核算每片耗时。
 *             3) 运行阶段不得对外设做初始化/复位/模式切换。本文件与 diag_io.h 的写门禁
 *                共同保证：RUN 阶段库对外设的写次数恒为 0，且可被计数校验（sample 里断言）。
 *
 *             调度模型：
 *               - 建表：diag_init() 按静态描述表展开成时间片序列，外设片按通道展开；
 *                 只有寄存器表里确实存在 CYCLE_READ 项的外设通道才进运行序列，
 *                 避免旧实现 40 项全排、多数在周期模式下什么都不检查的空转。
 *               - 推进：每次 diag_run_step() 在 window_us 时间窗内连续执行整数个时间片，
 *                 装不下下一个片就退出；一轮走完即返回，不在单个周期内刷完整轮。
 *               - 每片单独进出临界区，中断延迟上限 = 单片耗时，而不是整窗口耗时。
 *
 *             本库的文件组织（一个物理外设一个文件，总体配置集中一处）：
 *               include/diaglib/diag_config.h + src/diag_config.c —— 移植层/运行层/板级层三段配置与能力协商；
 *               src/periph/diag_<外设>.c                          —— 该外设的寄存器表、基址换算、诊断入口、组描述符；
 *               src/diag_groups.h                                 —— 组描述符宏与各 extern 声明；
 *               src/diag_reg_groups.c                             —— 组注册表（枚举顺序即建片与基线采集顺序）；
 *               src/diag_reg_diag.c                               —— 寄存器级诊断引擎与错误码归一；
 *               src/feat/diag_feat_*.c                            —— 功能级诊断（回环/读写/定时比对），按名字取寄存器；
 *               src/feat/diag_feat_common.c                       —— 功能项注册表，本文件按它追加功能时间片；
 *               src/diag_sched.c（本文件）                        —— 唯一的状态所有权与时间片调度，不认识任何寄存器地址。
 * 合同需求:   交付-1/交付-2 的统一分片调度：R2.1~R2.3 寄存器级、R3.1 指令集、R5.1 RAM/ROM、R6.2/R7.3/R8.3/R9.2/R10.2/R11.2/R12.2 功能级
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <string.h>

#include "diag_api.h"
#include "diag_internal.h"
#include "errno_diag.h"
#include "peripheral_reg.h"
#include "ram_diag.h"
#include "diag_kernel.h"
#include "feat/diag_feat.h"

#define DIAG_VERSION_STR "diaglib-1500k 1.0.0 (LS2K1500)"

#define MAX_SLICES (96)
#define NAME_BYTES (40)
#define US_PER_REG (4u) /* 单个寄存器的标称诊断耗时：按"每寄存器最多 2 次访问(写+回读)、每次约 2us"折算，需上板标定 */
#define US_PER_DEV (8u)  /* 每个外设片的固定开销（基址换算、PCIe 配置读等） */

typedef int (*diag_exec_fn)(uint64_t arg, diag_phase_t phase);

/* 静态描述项：外设项会按通道展开成多个时间片 */
typedef struct
{
    const char  *name;     /* 片名（外设项自动追加通道号） */
    const char  *group;    /* 寄存器组名（非外设项为 NULL） */
    uint32_t     grp_bit;  /* DIAG_GRP_* */
    uint64_t     channels; /* 非外设项的展开片数；外设项填 0，通道数取自寄存器组描述符 */
    diag_exec_fn fn;
    uint32_t     est_us;   /* 非外设项的标称耗时；外设项忽略此值，按寄存器数折算 */
    uint8_t      kind;     /* diag_slice_kind_t */
    uint8_t      boot_only;/* 1=只参与上电全诊断 */
} item_desc_t;

/* 一个时间片 */
typedef struct
{
    char         name[ NAME_BYTES ];
    uint32_t     grp_bit;
    uint8_t      kind;
    uint8_t      in_boot;
    uint8_t      in_run;
    uint32_t     est_us;
    diag_exec_fn fn;
    uint64_t     arg;

    uint32_t     runs;
    uint32_t     errors;
    int          last_err;
    uint64_t     max_us;
} slice_t;

typedef struct
{
    const diag_port_t *port;
    diag_config_t      cfg;
    diag_phase_t       phase;
    int                ready;

    slice_t            slices[ MAX_SLICES ];
    uint32_t           slice_cnt;

    uint16_t           run_order[ MAX_SLICES ]; /* 参与运行序列的片下标，紧凑排列 */
    uint16_t           run_total;
    uint16_t           run_pos;                 /* 下一个待执行的 run_order 下标 */
    uint8_t            round_done;

    diag_item_info_t   view[ MAX_SLICES ];      /* diag_item_table() 的返回视图 */

    diag_run_stat_t    st;

    ramDiag_t          ram;
    romDiag_t          rom;

    uint64_t           wr_blocked;
    uint64_t           wr_issued;
} diag_state_t;

static diag_state_t g_diag;

/* ---- 特殊时间片 ---- */

static int slice_baseline_reg(uint64_t arg, diag_phase_t phase);
static int slice_ram(uint64_t arg, diag_phase_t phase);
static int slice_rom(uint64_t arg, diag_phase_t phase);

/* ---- 外设通道展开数（取自 src/periph/ 里的寄存器组描述符，本文件不再重复定义）---- */

/*
 * 静态描述表 —— 顺序即上电阶段的执行顺序，也是运行阶段一轮内的推进顺序。
 * 排布原则：
 *   1) 先采基线（纯读），再做任何可能改寄存器的动作。这样即便上电阶段的恢复写入
 *      出了偏差，运行阶段也会以基线漂移的形式报出来，而不是把错误基线静默带上；
 *   2) CPU 侧（通用寄存器/指令）在前，外设次之，最重的 RAM/ROM 放最后；
 *   3) RAM/ROM 自管内部游标，各只占一个表项。
 * channels：外设项填 0，建片时按 group 从寄存器组描述符取实际通道数；
 *           非外设项（指令类等）填展开个数。
 */
static const item_desc_t g_item_desc[] = {
    { "reg_baseline"     , NULL              , DIAG_GRP_INT_REG , 1, slice_baseline_reg, 0, DIAG_SL_READONLY, 1 },

    { "gen_reg"          , NULL              , DIAG_GRP_KERNEL  , 1, diag_item_gen_reg, 60, DIAG_SL_READONLY, 0 },
    { "inst"             , NULL              , DIAG_GRP_INST    , DIAG_INST_SLICES, diag_item_inst, 150, DIAG_SL_READONLY, 0 },

    { "conf_reg_baseline", NULL              , DIAG_GRP_CONF_REG, 1, diag_item_conf_reg_baseline, 20, DIAG_SL_READONLY, 1 },
    { "conf_reg"         , NULL              , DIAG_GRP_CONF_REG, 1, diag_item_conf_reg, 30, DIAG_SL_READONLY, 0 },

    { "bridge_int_ctrl"  , "bridge_int_ctrl" , DIAG_GRP_INT_REG , 0, diag_bridge_int_ctrl_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "node_io_int"      , "node_io_int"     , DIAG_GRP_INT_REG , 0, diag_node_io_int_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "ext_io_int"       , "ext_io_int"      , DIAG_GRP_INT_REG , 0, diag_ext_io_int_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "cross_switch"     , "cross_switch"    , DIAG_GRP_BUS_REG , 0, diag_cross_switch_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "dma"              , "dma"             , DIAG_GRP_BUS_REG , 0, diag_dma_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "pcie_conf"        , "pcie_conf"       , DIAG_GRP_BUS_REG , 0, diag_pcie_conf_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "pcie_port_conf"   , "pcie_port_conf"  , DIAG_GRP_BUS_REG , 0, diag_pcie_port_conf_reg, 0, DIAG_SL_DEV_WR, 0 },

    { "uart"             , "uart"            , DIAG_GRP_IF_REG  , 0, diag_uart_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "spi"              , "spi"             , DIAG_GRP_IF_REG  , 0, diag_spi_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "i2c"              , "i2c"             , DIAG_GRP_IF_REG  , 0, diag_i2c_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "can"              , "can"             , DIAG_GRP_IF_REG  , 0, diag_can_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "pwm"              , "pwm"             , DIAG_GRP_IF_REG  , 0, diag_pwm_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "gmac"             , "gmac"            , DIAG_GRP_IF_REG  , 0, diag_gmac_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "gpio_node"        , "node_gpio"       , DIAG_GRP_IF_REG  , 0, diag_node_gpio_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "gpio_southbridge" , "southbridge_gpio", DIAG_GRP_IF_REG  , 0, diag_southbridge_gpio_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "crypto"           , "des"             , DIAG_GRP_IF_REG  , 0, diag_crypto_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "hpet"             , "hpet"            , DIAG_GRP_IF_REG  , 0, diag_hpet_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "sdio"             , "sdio"            , DIAG_GRP_IF_REG  , 0, diag_sdio_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "emmc"             , "emmc"            , DIAG_GRP_IF_REG  , 0, diag_emmc_reg, 0, DIAG_SL_DEV_WR, 0 },

    { "ram"              , NULL              , DIAG_GRP_RAM     , 1, slice_ram, 0, DIAG_SL_RAM_RW, 0 },
    { "rom_crc"          , NULL              , DIAG_GRP_ROM     , 1, slice_rom, 0, DIAG_SL_CRC, 0 },
};

#define ITEM_DESC_COUNT (sizeof(g_item_desc) / sizeof(g_item_desc[ 0 ]))

/* ---- 小工具 ---- */

static void copy_name(char *dst, const char *src)
{
    int i = 0;
    while ((src[ i ] != '\0') && (i < (NAME_BYTES - 1)))
    {
        dst[ i ] = src[ i ];
        i++;
    }
    dst[ i ] = '\0';
}

/* 外设片名追加通道号："uart" + 3 -> "uart3"；单通道项保持原名 */
static void make_name(char *dst, const char *base, uint64_t ch, int append_ch)
{
    int  i = 0;
    char num[ 12 ];
    int  n = 0, k;

    copy_name(dst, base);
    while (dst[ i ] != '\0')
    {
        i++;
    }
    if (!append_ch)
    {
        return;
    }
    do
    {
        num[ n++ ] = (char)('0' + (int)(ch % 10));
        ch /= 10;
    } while (ch != 0);
    for (k = n - 1; (k >= 0) && (i < NAME_BYTES - 1); k--)
    {
        dst[ i++ ] = num[ k ];
    }
    dst[ i ] = '\0';
}

static uint32_t group_reg_count(const char *group)
{
    const diag_reg_group_t *grp = diag_reg_group_find(group);
    return (grp != NULL) ? grp->reg_cnt : 0;
}

/* 外设组的通道数（组名未在 src/periph/ 注册时返回 0，该项不建片） */
static uint32_t group_channels(const char *group)
{
    const diag_reg_group_t *grp = diag_reg_group_find(group);
    return (grp != NULL) ? (uint32_t)grp->channels : 0;
}

/* ---- 状态/端口访问器 ---- */

diag_phase_t diag_int_phase(void)
{
    return g_diag.phase;
}

int diag_int_ready(void)
{
    return g_diag.ready;
}

const diag_port_t *diag_int_port(void)
{
    return g_diag.port;
}

uint64_t diag_now_us(void)
{
    if ((g_diag.port == NULL) || (g_diag.port->now_us == NULL))
    {
        return 0;
    }
    return g_diag.port->now_us();
}

diag_irq_flags_t diag_crit_enter(void)
{
    if ((g_diag.port == NULL) || (g_diag.port->crit_enter == NULL))
    {
        return 0;
    }
    return g_diag.port->crit_enter();
}

void diag_crit_exit(diag_irq_flags_t flags)
{
    if ((g_diag.port == NULL) || (g_diag.port->crit_exit == NULL))
    {
        return;
    }
    g_diag.port->crit_exit(flags);
}

void diag_log(const char *fmt, ...)
{
    va_list ap;

    if ((g_diag.port == NULL) || (g_diag.port->log == NULL))
    {
        return;
    }
    va_start(ap, fmt);
    g_diag.port->log(fmt, ap);
    va_end(ap);
}

/* ---- 写门禁（diag_io.h 的 DIAG_WRITE 依赖这三项）---- */

int diag_io_write_allowed(void)
{
    return (g_diag.ready == 1) && (g_diag.phase == DIAG_PHASE_BOOT);
}

void diag_io_write_trace(uint64_t addr, uint32_t width, uint64_t val)
{
    (void)addr;
    (void)width;
    (void)val;
    g_diag.wr_issued++;
}

void diag_io_write_blocked(uint64_t addr, uint32_t width, uint64_t val)
{
    g_diag.wr_blocked++;
    DIAG_LOG("diag: BLOCKED peripheral write addr=0x%lx width=%u val=0x%lx\r\n", addr, width, val);
}

uint64_t diag_write_blocked_count(void)
{
    return g_diag.wr_blocked;
}

uint64_t diag_write_issued_count(void)
{
    return g_diag.wr_issued;
}

/* ---- 特殊时间片实现 ---- */

static int slice_baseline_reg(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return diag_reg_baseline_capture_all();
}

static int slice_ram(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return (int)diagIntfRam(&g_diag.ram);
}

static int slice_rom(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return (int)diagIntfConstRam(&g_diag.rom);
}

/* ---- 建表 ---- */

static int build_slices(void)
{
    const item_desc_t *d;
    slice_t           *s;
    uint32_t           i, regcnt, est, nch, f_cnt;
    uint64_t           ch;

    g_diag.slice_cnt = 0;
    g_diag.run_total = 0;

    for (i = 0; i < ITEM_DESC_COUNT; i++)
    {
        const diag_periph_conf_t *pc;
        uint32_t                  mask;

        d = &g_item_desc[ i ];
        if (d->group == NULL)
        {
            pc   = NULL;
            nch  = (uint32_t)d->channels;
            mask = 1u; /* 非外设项：单片，内部自行推进游标 */
        }
        else
        {
            pc  = diag_board_periph(d->group);
            nch = group_channels(d->group);
            if (nch == 0)
            {
                continue; /* src/periph/ 里没有这个组（换芯片后删掉的外设文件） */
            }
            /* 板级裁剪：只展开板上实存且允许诊断的通道 */
            mask = (pc != NULL) ? pc->chan_mask : ((nch >= 32u) ? 0xFFFFFFFFu : ((1u << nch) - 1u));
        }

        for (ch = 0; ch < nch; ch++)
        {
            if ((mask & (1u << ch)) == 0)
            {
                continue;
            }
            if (g_diag.slice_cnt >= MAX_SLICES)
            {
                return ERR_DIAG_PARAM;
            }
            s = &g_diag.slices[ g_diag.slice_cnt ];
            (void)memset(s, 0, sizeof(*s));

            make_name(s->name, d->name, ch, (nch > 1) ? 1 : 0);
            s->grp_bit = d->grp_bit;
            s->kind    = d->kind;
            s->fn      = d->fn;
            s->arg     = ch;

            /* 标称耗时：外设按寄存器条数折算，RAM/ROM 按分片字节数折算 */
            if (d->group != NULL)
            {
                regcnt    = group_reg_count(d->group);
                s->est_us = US_PER_DEV + regcnt * US_PER_REG;
            }
            else if (d->grp_bit == DIAG_GRP_RAM)
            {
                s->est_us = (g_diag.cfg.ram_bytes_per_slice * 40u) / 512u;
            }
            else if (d->grp_bit == DIAG_GRP_ROM)
            {
                s->est_us = (g_diag.cfg.rom_bytes_per_slice * 20u) / 4096u;
            }
            else
            {
                s->est_us = d->est_us;
            }
            if (s->est_us == 0)
            {
                s->est_us = 1;
            }

            s->in_boot = ((g_diag.cfg.group_mask & d->grp_bit) != 0) ? 1 : 0;
            /* 业务占用组：BOOT 也不做写型自检，只保留 RUN 的 CYCLE_READ 比对 */
            if ((pc != NULL) && (pc->boot_write == 0))
            {
                s->in_boot = 0;
            }
            s->in_run  = 0;
            if ((g_diag.cfg.group_mask & d->grp_bit) != 0)
            {
                if (d->boot_only)
                {
                    s->in_run = 0;
                }
                else if (d->group != NULL)
                {
                    /* 外设：表里没有 CYCLE_READ 项就不进运行序列（排进去只是空转） */
                    s->in_run = (uint8_t)diag_reg_group_has_cycle_read(d->group);
                }
                else
                {
                    s->in_run = 1;
                }
            }

            if (s->in_run)
            {
                g_diag.run_order[ g_diag.run_total ] = (uint16_t)g_diag.slice_cnt;
                g_diag.run_total++;
            }

            g_diag.view[ g_diag.slice_cnt ].name      = s->name;
            g_diag.view[ g_diag.slice_cnt ].group     = s->grp_bit;
            g_diag.view[ g_diag.slice_cnt ].kind      = s->kind;
            g_diag.view[ g_diag.slice_cnt ].boot_only = d->boot_only;
            g_diag.view[ g_diag.slice_cnt ].in_run    = s->in_run;
            g_diag.view[ g_diag.slice_cnt ].in_boot   = s->in_boot;
            g_diag.view[ g_diag.slice_cnt ].est_us    = s->est_us;

            g_diag.slice_cnt++;
        }
    }

    /* ---- 功能级诊断（src/feat/）----
       排在所有寄存器级时间片之后：先证明控制器本身读写正常，再跑一圈真实数据。
       三项门槛缺一不可：
         1) 能力协商里该功能为 present（板级前提没填够 = 缺失，不建片也不报错）；
         2) 所属分组在 cfg.group_mask 内（受总体配置裁剪）；
         3) ready() 通过（芯片层寄存器名可解析、介质钩子可用等运行期才知道的条件）。
       run_ok=0 的项会真写外设/介质，BOOT 跑完就恢复，绝不进运行序列。 */
    {
        const diag_feat_t *feats = diag_feat_list(&f_cnt);
        const diag_feat_t *f;

        for (i = 0; i < f_cnt; i++)
        {
            f = &feats[ i ];
            if (!diag_board_feat(f->feat_bit) || ((g_diag.cfg.group_mask & f->grp_bit) == 0) ||
                (f->ready == NULL) || (f->exec == NULL) || (f->ready() == 0))
            {
                continue;
            }
            if (g_diag.slice_cnt >= MAX_SLICES)
            {
                return ERR_DIAG_PARAM;
            }
            s = &g_diag.slices[ g_diag.slice_cnt ];
            (void)memset(s, 0, sizeof(*s));
            make_name(s->name, f->name, 0, 0);
            s->grp_bit = f->grp_bit;
            s->kind    = f->kind;
            s->fn      = f->exec;
            s->arg     = 0;
            s->est_us  = (f->est_us != 0) ? f->est_us : 1u;
            s->in_boot = 1;
            s->in_run  = f->run_ok;

            if (s->in_run)
            {
                g_diag.run_order[ g_diag.run_total ] = (uint16_t)g_diag.slice_cnt;
                g_diag.run_total++;
            }

            g_diag.view[ g_diag.slice_cnt ].name      = s->name;
            g_diag.view[ g_diag.slice_cnt ].group     = s->grp_bit;
            g_diag.view[ g_diag.slice_cnt ].kind      = s->kind;
            g_diag.view[ g_diag.slice_cnt ].boot_only = (s->in_run == 0) ? 1 : 0;
            g_diag.view[ g_diag.slice_cnt ].in_run    = s->in_run;
            g_diag.view[ g_diag.slice_cnt ].in_boot   = s->in_boot;
            g_diag.view[ g_diag.slice_cnt ].est_us    = s->est_us;

            g_diag.slice_cnt++;
        }
    }

    g_diag.run_pos = 0;

    est = 0;
    for (i = 0; i < g_diag.run_total; i++)
    {
        est += g_diag.slices[ g_diag.run_order[ i ] ].est_us;
    }
    g_diag.st.est_total_us = est;

    return 0;
}

/* ---- 执行一个时间片 ---- */

static int run_slice(slice_t *s, diag_phase_t phase, uint64_t *span_us)
{
    diag_irq_flags_t flags;
    uint64_t         t0, t1;
    int              r;

    *span_us     = 0;
    g_diag.phase = phase;

    flags = diag_crit_enter();
    t0    = diag_now_us();
    r     = s->fn(s->arg, phase);
    t1    = diag_now_us();
    diag_crit_exit(flags);

    *span_us = t1 - t0;
    s->runs++;
    if (s->max_us < *span_us)
    {
        s->max_us = *span_us;
    }
    /*
     * 自适应标称耗时：建表时的 est_us 是按"寄存器条数"估的，肯定不准。
     * 用实测最大值把它抬上去，下一轮起时间窗切分就会自动收敛，
     * 不至于出现"按估算还有余量、实际却把周期挤爆"。
     */
    if ((phase == DIAG_PHASE_RUN) && (*span_us > s->est_us))
    {
        s->est_us = (uint32_t)*span_us;
    }
    if (r != 0)
    {
        s->errors++;
        s->last_err        = r;
        g_diag.st.errors++;
        g_diag.st.last_err = r;
        DIAG_LOG("diag: %s failed, err=%d (%s)\r\n", s->name, r, diag_strerror(r));
    }
    copy_name(g_diag.st.last_item, s->name);

    /* 收尾即回到 RUN：非诊断时段一律禁止库对外设写入 */
    g_diag.phase = DIAG_PHASE_RUN;

    return r;
}

/* ---- 公共接口 ---- */

const char *diag_version(void)
{
    return DIAG_VERSION_STR;
}

diag_phase_t diag_phase(void)
{
    return g_diag.phase;
}

int diag_init(const diag_port_t *port, const diag_config_t *cfg)
{
    diag_config_t local;

    /* 端口校验 + 运行参数缺省填充 + 板级配置绑定与能力协商，全部在 diag_config.c */
    if (diag_config_load(port, cfg, &local) != 0)
    {
        return ERR_DIAG_PARAM;
    }

    g_diag.port          = port;
    g_diag.cfg           = local;
    g_diag.ready         = 0;
    g_diag.phase         = DIAG_PHASE_BOOT;
    g_diag.wr_blocked    = 0;
    g_diag.wr_issued     = 0;
    g_diag.round_done    = 0;
    (void)memset(&g_diag.st, 0, sizeof(g_diag.st));
    g_diag.st.inited = 1;

    g_diag.ram.mdb.addr       = port->ram_base;
    g_diag.ram.mdb.len        = port->ram_len;
    g_diag.ram.mdb.diagSize   = local.ram_bytes_per_slice;
    g_diag.ram.mdb.remainSize = port->ram_len;
    g_diag.ram.mdb.mode       = ST_INIT_MODE;
    g_diag.ram.method         = GALPAT_MODE;
    if (diag_ram_param_check(&g_diag.ram) != 0)
    {
        return ERR_DIAG_WS_OVERLAP;
    }

    g_diag.rom.mdb.addr       = port->rom_base;
    g_diag.rom.mdb.len        = port->rom_len;
    g_diag.rom.mdb.diagSize   = local.rom_bytes_per_slice;
    g_diag.rom.mdb.remainSize = port->rom_len;
    g_diag.rom.mdb.mode       = ST_INIT_MODE;
    if (diag_rom_param_check(&g_diag.rom) != 0)
    {
        return ERR_DIAG_PARAM;
    }

    /* 建表需要知道阶段归属，故 ready 在建表前置 1：此时还没有任何写入口被打开 */
    g_diag.ready = 1;
    return build_slices();
}

int diag_boot_diag(void)
{
    uint64_t span, t0, t1;
    uint32_t i, f_cnt;
    int      first_err = 0;
    int      r;

    if (!g_diag.ready)
    {
        return ERR_DIAG_NOT_INIT;
    }

    t0                = diag_now_us();
    g_diag.ram.mdb.mode = ST_INIT_MODE; /* 上电：整区扫一遍 */
    g_diag.rom.mdb.mode = ST_INIT_MODE; /* 上电：建 CRC 基线 */
    g_diag.ready      = 1;

    /* 带跨次比较状态的功能项先复位滚动基准：否则重复 init / 二次上电会拿上一轮的
       采样做差，报出与硬件无关的偏差（主机自检里连续跑多块板正是这种情况）。 */
    {
        const diag_feat_t *feats = diag_feat_list(&f_cnt);

        for (i = 0; i < f_cnt; i++)
        {
            if (feats[ i ].reset != NULL)
            {
                feats[ i ].reset();
            }
        }
    }

    for (i = 0; i < g_diag.slice_cnt; i++)
    {
        if (!g_diag.slices[ i ].in_boot)
        {
            continue;
        }
        r = run_slice(&g_diag.slices[ i ], DIAG_PHASE_BOOT, &span);
        if (r != 0)
        {
            if (first_err == 0)
            {
                first_err = r;
            }
            if (g_diag.cfg.stop_on_error)
            {
                break;
            }
        }
    }

    /* 全量之后 RAM 转入分片模式，游标复位 */
    g_diag.ram.mdb.mode       = ST_CYCLE_MODE;
    g_diag.ram.mdb.remainSize = g_diag.ram.mdb.len;
    g_diag.phase              = DIAG_PHASE_RUN;

    t1                   = diag_now_us();
    g_diag.st.boot_span_us = t1 - t0;

    return first_err;
}

int diag_run_step(void)
{
    uint64_t t_start, t_now, span;
    slice_t *s;
    int      r, first_err = 0;
    int      executed = 0;

    if (!g_diag.ready)
    {
        return ERR_DIAG_NOT_INIT;
    }
    if (g_diag.run_total == 0)
    {
        return 0;
    }

    g_diag.phase      = DIAG_PHASE_RUN;
    g_diag.round_done = 0;
    t_start           = diag_now_us();

    while (g_diag.run_pos < g_diag.run_total)
    {
        s = &g_diag.slices[ g_diag.run_order[ g_diag.run_pos ] ];

        /* 第一个片无条件执行，保证每轮都有推进；之后按时间窗收口 */
        if (executed != 0)
        {
            t_now = diag_now_us();
            if (((t_now - t_start) + s->est_us) > g_diag.cfg.window_us)
            {
                break;
            }
        }

        r = run_slice(s, DIAG_PHASE_RUN, &span);
        g_diag.run_pos++;
        executed++;
        if (r != 0)
        {
            first_err = r;
            if (g_diag.cfg.stop_on_error)
            {
                break;
            }
        }
        if (g_diag.run_pos >= g_diag.run_total)
        {
            /* 一轮走完：复位游标并返回，不在一次调用里连刷多轮 */
            g_diag.run_pos    = 0;
            g_diag.round_done = 1;
            g_diag.st.rounds++;
            break;
        }
    }

    t_now                  = diag_now_us();
    span                   = t_now - t_start;
    g_diag.st.slice_pos    = g_diag.run_pos;
    g_diag.st.slice_total  = g_diag.run_total;
    g_diag.st.round_done   = g_diag.round_done;
    g_diag.st.last_span_us = span;
    if (g_diag.st.max_span_us < span)
    {
        g_diag.st.max_span_us = span;
    }
    if (span > g_diag.cfg.window_us)
    {
        g_diag.st.overrun++;
    }

    return first_err;
}

void diag_run_status(diag_run_stat_t *st)
{
    if (st == NULL)
    {
        return;
    }
    *st = g_diag.st;
}

int diag_item_stats(diag_item_stat_t *out, int max, int *count)
{
    int i, n = 0;

    if ((out == NULL) || (max <= 0) || !g_diag.ready)
    {
        return ERR_DIAG_PARAM;
    }
    for (i = 0; (i < (int)g_diag.slice_cnt) && (n < max); i++)
    {
        out[ n ].name     = g_diag.slices[ i ].name;
        out[ n ].runs     = g_diag.slices[ i ].runs;
        out[ n ].errors   = g_diag.slices[ i ].errors;
        out[ n ].last_err = g_diag.slices[ i ].last_err;
        out[ n ].max_us   = g_diag.slices[ i ].max_us;
        n++;
    }
    if (count != NULL)
    {
        *count = n;
    }
    return 0;
}

int diag_item_stat_at(uint32_t idx, diag_item_stat_t *out)
{
    const slice_t *s;

    if ((out == NULL) || !g_diag.ready || (idx >= g_diag.slice_cnt))
    {
        return ERR_DIAG_PARAM;
    }
    s = &g_diag.slices[ idx ];
    out->name     = s->name;
    out->runs     = s->runs;
    out->errors   = s->errors;
    out->last_err = s->last_err;
    out->max_us   = s->max_us;
    return 0;
}

const diag_item_info_t *diag_item_table(uint32_t *n)
{
    if (n != NULL)
    {
        *n = g_diag.ready ? g_diag.slice_cnt : 0;
    }
    return g_diag.view;
}
