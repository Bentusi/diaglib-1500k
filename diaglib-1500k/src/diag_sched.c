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
    uint64_t     channels; /* 展开通道数，非外设项填 1 */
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

    const diag_board_conf_t *board;
    uint32_t           feat_present;
    uint32_t           feat_absent;

    uint64_t           wr_blocked;
    uint64_t           wr_issued;
} diag_state_t;

static diag_state_t g_diag;

/* ---- 特殊时间片 ---- */

static int slice_baseline_reg(uint64_t arg, diag_phase_t phase);
static int slice_ram(uint64_t arg, diag_phase_t phase);
static int slice_rom(uint64_t arg, diag_phase_t phase);

/* ---- 外设通道展开数（与原 dev_diags 覆盖集对齐，多的通道默认按表存在）---- */

#define CH_DMA            (1)
#define CH_BRIDGE_INT     (1)
#define CH_NODE_IO_INT    (1)
#define CH_EXT_IO_INT     (1)
#define CH_CROSS_SWITCH   (1)
#define CH_CAN            (6)
#define CH_NODE_GPIO      (1)
#define CH_SOUTHBRIDGE_GPIO (1)
#define CH_CRYPTO         (1)
#define CH_PCIE_CONF      (1)
#define CH_PCIE_PORT      (1)
#define CH_SPI            (4)
#define CH_UART           (11)
#define CH_SDIO           (1)
#define CH_EMMC           (1)
#define CH_HPET           (1)
#define CH_I2C            (4)
#define CH_PWM            (6)
#define CH_GMAC           (2)

/*
 * 静态描述表 —— 顺序即上电阶段的执行顺序，也是运行阶段一轮内的推进顺序。
 * 排布原则：
 *   1) 先采基线（纯读），再做任何可能改寄存器的动作。这样即便上电阶段的恢复写入
 *      出了偏差，运行阶段也会以基线漂移的形式报出来，而不是把错误基线静默带上；
 *   2) CPU 侧（通用寄存器/指令）在前，外设次之，最重的 RAM/ROM 放最后；
 *   3) RAM/ROM 自管内部游标，各只占一个表项。
 */
static const item_desc_t g_item_desc[] = {
    { "reg_baseline",     NULL,                DIAG_GRP_INT_REG, 1,                  slice_baseline_reg,          0,   DIAG_SL_READONLY, 1 },

    { "gen_reg",          NULL,                DIAG_GRP_KERNEL,  1,                  diag_item_gen_reg,           60,  DIAG_SL_READONLY, 0 },
    { "inst",             NULL,                DIAG_GRP_INST,    DIAG_INST_SLICES,   diag_item_inst,              150, DIAG_SL_READONLY, 0 },

    { "conf_reg_baseline", NULL,               DIAG_GRP_CONF_REG, 1,                 diag_item_conf_reg_baseline, 20,  DIAG_SL_READONLY, 1 },
    { "conf_reg",         NULL,                DIAG_GRP_CONF_REG, 1,                 diag_item_conf_reg,          30,  DIAG_SL_READONLY, 0 },

    { "bridge_int_ctrl",  "bridge_int_ctrl",   DIAG_GRP_INT_REG, CH_BRIDGE_INT,      diag_bridge_int_ctrl_reg,    0,   DIAG_SL_DEV_WR,   0 },
    { "node_io_int",      "node_io_int",       DIAG_GRP_INT_REG, CH_NODE_IO_INT,     diag_node_io_int_reg,        0,   DIAG_SL_DEV_WR,   0 },
    { "ext_io_int",       "ext_io_int",        DIAG_GRP_INT_REG, CH_EXT_IO_INT,      diag_ext_io_int_reg,         0,   DIAG_SL_DEV_WR,   0 },
    { "cross_switch",     "cross_switch",      DIAG_GRP_BUS_REG, CH_CROSS_SWITCH,    diag_cross_switch_reg,       0,   DIAG_SL_DEV_WR,   0 },
    { "dma",              "dma",               DIAG_GRP_BUS_REG, CH_DMA,             diag_dma_reg,                0,   DIAG_SL_DEV_WR,   0 },
    { "pcie_conf",        "pcie_conf",         DIAG_GRP_BUS_REG, CH_PCIE_CONF,       diag_pcie_conf_reg,          0,   DIAG_SL_DEV_WR,   0 },
    { "pcie_port_conf",   "pcie_port_conf",    DIAG_GRP_BUS_REG, CH_PCIE_PORT,       diag_pcie_port_conf_reg,     0,   DIAG_SL_DEV_WR,   0 },

    { "uart",             "uart",              DIAG_GRP_IF_REG,  CH_UART,            diag_uart_reg,               0,   DIAG_SL_DEV_WR,   0 },
    { "spi",              "spi",               DIAG_GRP_IF_REG,  CH_SPI,             diag_spi_reg,                0,   DIAG_SL_DEV_WR,   0 },
    { "i2c",              "i2c",               DIAG_GRP_IF_REG,  CH_I2C,             diag_i2c_reg,                0,   DIAG_SL_DEV_WR,   0 },
    { "can",              "can",               DIAG_GRP_IF_REG,  CH_CAN,             diag_can_reg,                0,   DIAG_SL_DEV_WR,   0 },
    { "pwm",              "pwm",               DIAG_GRP_IF_REG,  CH_PWM,             diag_pwm_reg,                0,   DIAG_SL_DEV_WR,   0 },
    { "gmac",             "gmac",              DIAG_GRP_IF_REG,  CH_GMAC,            diag_gmac_reg,               0,   DIAG_SL_DEV_WR,   0 },
    { "gpio_node",        "node_gpio",         DIAG_GRP_IF_REG,  CH_NODE_GPIO,       diag_node_gpio_reg,          0,   DIAG_SL_DEV_WR,   0 },
    { "gpio_southbridge", "southbridge_gpio",  DIAG_GRP_IF_REG,  CH_SOUTHBRIDGE_GPIO, diag_southbridge_gpio_reg,   0,   DIAG_SL_DEV_WR,   0 },
    { "crypto",           "des",               DIAG_GRP_IF_REG,  CH_CRYPTO,          diag_crypto_reg,             0,   DIAG_SL_DEV_WR,   0 },
    { "hpet",             "hpet",              DIAG_GRP_IF_REG,  CH_HPET,            diag_hpet_reg,               0,   DIAG_SL_DEV_WR,   0 },
    { "sdio",             "sdio",              DIAG_GRP_IF_REG,  CH_SDIO,            diag_sdio_reg,               0,   DIAG_SL_DEV_WR,   0 },
    { "emmc",             "emmc",              DIAG_GRP_IF_REG,  CH_EMMC,            diag_emmc_reg,               0,   DIAG_SL_DEV_WR,   0 },

    { "ram",              NULL,                DIAG_GRP_RAM,     1,                  slice_ram,                   0,   DIAG_SL_RAM_RW,   0 },
    { "rom_crc",          NULL,                DIAG_GRP_ROM,     1,                  slice_rom,                   0,   DIAG_SL_CRC,      0 },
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

/* 板级协商表里查该外设组的约束（无板级配置或未列出返回 NULL=不裁剪） */
static const diag_periph_conf_t *board_periph(const char *group)
{
    uint32_t i;

    if ((g_diag.board == NULL) || (group == NULL) || (g_diag.board->periphs == NULL))
    {
        return NULL;
    }
    for (i = 0; i < g_diag.board->periph_cnt; i++)
    {
        if ((g_diag.board->periphs[ i ].group != NULL) &&
            (strcmp(g_diag.board->periphs[ i ].group, group) == 0))
        {
            return &g_diag.board->periphs[ i ];
        }
    }
    return NULL;
}

/* 由板级配置推导能力位。缺失=禁用而非失败，供验收清单与自检输出使用。 */
static void board_compute_features(void)
{
    const diag_board_conf_t *b = g_diag.board;
    uint32_t                 f = 0;

    if (b == NULL)
    {
        g_diag.feat_present = 0;
        g_diag.feat_absent  = 0; /* 未知，而非缺失 */
        return;
    }
    if ((b->pwm_loop != NULL) && (b->pwm_loop->master_ch != DIAG_BOARD_NO_CH) &&
        (b->pwm_loop->slave_ch != DIAG_BOARD_NO_CH) && (b->pwm_loop->freq_hz != 0))
    {
        f |= DIAG_FEAT_PWM_LOOPBACK;
    }
    if ((b->spi_nor != NULL) && (b->spi_nor->erase != NULL) && (b->spi_nor->write != NULL) &&
        (b->spi_nor->read != NULL) && (b->spi_nor->diag_len != 0))
    {
        f |= DIAG_FEAT_SPI_NOR;
    }
    if ((b->ecc != NULL) && (b->ecc->present != 0))
    {
        f |= DIAG_FEAT_DDR_ECC;
    }
    if ((b->gmac_comm != NULL) && (b->gmac_comm->mode != DIAG_GMAC_COMM_NONE))
    {
        f |= DIAG_FEAT_GMAC_COMM;
    }
    if ((b->uart_comms != NULL) && (b->uart_comm_cnt != 0))
    {
        f |= DIAG_FEAT_UART_COMM;
    }
    if ((b->i2c_slaves != NULL) && (b->i2c_cnt != 0))
    {
        f |= DIAG_FEAT_I2C_COMM;
    }
    if ((b->gpio_pairs != NULL) && (b->gpio_cnt != 0))
    {
        f |= DIAG_FEAT_GPIO_PAIRS;
    }
    if ((b->hpet_cmp != NULL) && (b->hpet_cmp->window_us != 0) && (b->hpet_cmp->tol_ppm != 0))
    {
        f |= DIAG_FEAT_HPET_CMP;
    }
    if (b->sdio_media != DIAG_SDIO_NONE)
    {
        f |= DIAG_FEAT_SDIO_RW;
    }

    g_diag.feat_present = f;
    g_diag.feat_absent  = DIAG_FEAT_ALL & ~f;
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
    uint32_t           i, regcnt, est;
    uint64_t           ch;

    g_diag.slice_cnt = 0;
    g_diag.run_total = 0;

    for (i = 0; i < ITEM_DESC_COUNT; i++)
    {
        const diag_periph_conf_t *pc;
        uint32_t                  mask;

        d  = &g_item_desc[ i ];
        pc = board_periph(d->group);
        if (d->group == NULL)
        {
            mask = 1u; /* 非外设项：单通道 */
        }
        else if (pc != NULL)
        {
            mask = pc->chan_mask; /* 板级裁剪：只展开实存且允许诊断的通道 */
        }
        else
        {
            mask = (d->channels >= 32u) ? 0xFFFFFFFFu : ((1u << d->channels) - 1u);
        }

        for (ch = 0; ch < d->channels; ch++)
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

            make_name(s->name, d->name, ch, (d->channels > 1) ? 1 : 0);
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

    if ((port == NULL) || (port->now_us == NULL) || (port->crit_enter == NULL) || (port->crit_exit == NULL))
    {
        return ERR_DIAG_PARAM;
    }
    if ((port->ram_base == 0) || (port->ram_len < RAM_DIAG_MAX_SLICE) || (port->rom_base == 0) || (port->rom_len == 0))
    {
        return ERR_DIAG_PARAM;
    }
    if (((port->ram_len % 8) != 0) || ((port->rom_len % 8) != 0))
    {
        return ERR_DIAG_PARAM; /* 诊断单元为 8 字节，长度必须对齐 */
    }

    (void)memset(&local, 0, sizeof(local));
    local.window_us           = 1000u;
    local.ram_bytes_per_slice = 512u;
    local.rom_bytes_per_slice = 4096u;
    local.group_mask          = DIAG_GRP_ALL;
    local.stop_on_error       = 0u;
    if (cfg != NULL)
    {
        local = *cfg;
    }
    if (local.window_us == 0)
    {
        local.window_us = 1000u;
    }
    if ((local.ram_bytes_per_slice == 0) || (local.ram_bytes_per_slice > RAM_DIAG_MAX_SLICE))
    {
        local.ram_bytes_per_slice = 512u;
    }
    if (local.rom_bytes_per_slice == 0)
    {
        local.rom_bytes_per_slice = 4096u;
    }
    if (local.group_mask == 0)
    {
        local.group_mask = DIAG_GRP_ALL;
    }
    if (((local.ram_bytes_per_slice % 8) != 0) || ((local.rom_bytes_per_slice % 8) != 0))
    {
        return ERR_DIAG_PARAM;
    }
    if (local.board != NULL)
    {
        if ((local.board->version != DIAG_BOARD_CONF_VERSION) ||
            (local.board->size < sizeof(diag_board_conf_t)))
        {
            return ERR_DIAG_PARAM; /* 结构版本不符：调用方与库不是同一套头文件 */
        }
    }

    g_diag.port          = port;
    g_diag.cfg           = local;
    g_diag.board         = local.board;
    g_diag.ready         = 0;
    g_diag.phase         = DIAG_PHASE_BOOT;
    g_diag.wr_blocked    = 0;
    g_diag.wr_issued     = 0;
    g_diag.round_done    = 0;
    (void)memset(&g_diag.st, 0, sizeof(g_diag.st));
    g_diag.st.inited = 1;
    board_compute_features();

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
    uint32_t i;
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

const diag_board_conf_t *diag_board(void)
{
    return g_diag.ready ? g_diag.board : NULL;
}

int diag_board_features(uint32_t *present, uint32_t *absent)
{
    if ((present == NULL) || (absent == NULL) || !g_diag.ready)
    {
        return ERR_DIAG_PARAM;
    }
    *present = g_diag.feat_present;
    *absent  = g_diag.feat_absent;
    return 0;
}
