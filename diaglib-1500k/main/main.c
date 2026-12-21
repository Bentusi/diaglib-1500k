/**************************************************************************************************
 * Filename:   main.c
 * Purpose:    diaglib-1500k 演示 + 回归自检（主机模拟，无需 2K1500 板卡即可跑通全流程）。
 *
 *             演示的调用序列就是真实工程里的调用序列：
 *               1) 组装 diag_port_t（时钟/临界区/日志 + RAM/ROM 诊断工作区）——
 *                  本文件用 port/host/diag_sim.c 的模型地址替代，板端改填独占段与 CSR 读写，
 *                  见 port/diag_port_template.c；
 *               2) 组装 diag_config_t（时间窗、分片粒度、参与分组）+ 板级配置
 *                  diag_board_conf_t（通道裁剪、写许可、扩展诊断前提）——
 *                  本文件 F 段用 MCI3R AMC01（MCC201）主控板的参考表，新板卡照抄改数值；
 *               3) diag_init() -> 上电阶段 diag_boot_diag() 一次性全量；
 *               4) 主控周期空闲钩子里 diag_run_step() 分片推进（板端对应 tmIdleTaskHook，
 *                  替换原 diagHardwareCycle()）；
 *               5) 运行期故障：diag_run_step() 返回错误码 + infoSetDiagError 分级上报，
 *                  并持续核对 st.overrun 与 diag_write_blocked_count() 是否仍为 0。
 *
 *             校验的硬约束（任一不满足即视为库的缺陷，不是演示失败）：
 *               1) 运行阶段对外设写次数为 0（硬件模型独立计数）；
 *               2) 单次 diag_run_step() 不超过配置窗口，超窗计数恒为 0；
 *               3) RAM 分片"备份-改写-恢复"后工作区内容不变；
 *               4) 故障注入能被运行阶段检出（常量区被篡改 -> ERR_CONST_RAM）；
 *               5) 板级配置只做裁剪与能力协商：缺件 = 禁用，不算诊断错误。
 *
 * build:      make -f Makefile.host demo   /  ./build-host/diag_demo
 *             或 cmake -S . -B build-host -DDIAG_HOST_SIM=ON && cmake --build build-host
 **************************************************************************************************/

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "diaglib/diag_api.h"
#include "diaglib/diag_config.h"
#include "diaglib/diag_io.h" /* 门禁自检需要直接用 writeb */
#include "diaglib/peripheral_reg.h"
#include "diaglib/errno_diag.h"
#include "../port/host/diag_sim.h"

/* ---- 诊断工作区：模拟环境用静态数组代替链接脚本里的独占段 ---- */

#define RAM_WS_BYTES (16u * 1024u) /* 上电全扫 + 运行期分片轮转 */
#define ROM_WS_BYTES (8u * 1024u)  /* 常量区 CRC 监测对象 */

static uint8_t g_ram_ws[ RAM_WS_BYTES ];
static uint8_t g_rom_ws[ ROM_WS_BYTES ];

static int g_fail;

#define CHECK(cond, fmt, ...)                                                                                            \
    do                                                                                                                   \
    {                                                                                                                    \
        if (!(cond))                                                                                                     \
        {                                                                                                                \
            printf("  [FAIL] " fmt "\n", ##__VA_ARGS__);                                                                 \
            g_fail++;                                                                                                    \
        }                                                                                                                \
        else                                                                                                             \
        {                                                                                                                \
            printf("  [ ok ] " fmt "\n", ##__VA_ARGS__);                                                                 \
        }                                                                                                                \
    } while (0)

/* CRC 用于校验"诊断跑完之后工作区内容原样恢复" */
static uint32_t checksum(const uint8_t *p, uint32_t len)
{
    uint32_t i, sum = 0;
    for (i = 0; i < len; i++)
    {
        sum = sum * 131u + p[ i ];
    }
    return sum;
}

static void fill_rom_pattern(void)
{
    uint32_t i;
    for (i = 0; i < ROM_WS_BYTES; i++)
    {
        g_rom_ws[ i ] = (uint8_t)(i * 7u + 3u);
    }
}

static void fill_ram_pattern(void)
{
    uint32_t i;
    for (i = 0; i < RAM_WS_BYTES; i++)
    {
        g_ram_ws[ i ] = (uint8_t)(i ^ (i >> 3));
    }
}

static void print_plan(const char *title)
{
    const diag_item_info_t *tbl;
    uint32_t                n = 0, i;
    uint32_t                run_cnt = 0, boot_only_cnt = 0, est_sum = 0;

    tbl = diag_item_table(&n);
    printf("%s\n", title);
    printf("  时间片总数 = %u\n", n);
    for (i = 0; i < n; i++)
    {
        if (tbl[ i ].in_run)
        {
            run_cnt++;
        }
        if (tbl[ i ].boot_only)
        {
            boot_only_cnt++;
        }
        est_sum += tbl[ i ].est_us;
    }
    printf("  参与运行期分片 = %u，仅上电执行 = %u，标称单轮总耗时 = %u us\n", run_cnt, boot_only_cnt, est_sum);

    for (i = 0; i < n; i++)
    {
        if ((i < 6) || (tbl[ i ].in_run && (run_cnt > 6) && (i > n - 4)))
        {
            printf("    - %-18s group=0x%02x kind=%u run=%u boot_only=%u est=%uus\n", tbl[ i ].name, tbl[ i ].group,
                   tbl[ i ].kind, tbl[ i ].in_run, tbl[ i ].boot_only, tbl[ i ].est_us);
        }
    }
    printf("\n");
}

/* 汇总各诊断项的累计执行情况 */
static void print_item_stats(void)
{
    diag_item_stat_t items[ 96 ];
    int              cnt = 0, k;

    diag_item_stats(items, 96, &cnt);
    printf("== 各诊断项执行情况（前 12 项）==\n");
    for (k = 0; (k < cnt) && (k < 12); k++)
    {
        printf("  %-18s runs=%-4u err=%-2u last=%-3d max=%llu us\n", items[ k ].name, items[ k ].runs,
               items[ k ].errors, items[ k ].last_err, (unsigned long long)items[ k ].max_us);
    }
}

/* ---- E/F 段用：板级 SPI NOR 钩子占位（只验证协商，不真正读写）---- */

static int stub_nor_erase(uint32_t addr)
{
    (void)addr;
    return 0;
}

static int stub_nor_write(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    (void)addr;
    (void)buf;
    (void)len;
    return 0;
}

static int stub_nor_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    (void)addr;
    (void)buf;
    (void)len;
    return 0;
}

/*
 * MCI3R AMC01 主控板（MCC201，LS2K1500）的板级配置参考表。
 * 依据工程归档中的 MCC201 原理图各页整理；标注 [待确认] 的项在装配状态/对端行为
 * 核实前一律按"能力缺失"处理（禁用对应扩展诊断，不算诊断错误）。
 * 新板卡移植：复制下面这段为 board_<name>，按原理图改表即可。
 */

/* 外设通道/写许可 */
static const diag_periph_conf_t s_mcc201_periphs[] = {
    /* UART0=调试口（P09 上拉引出），UART3=面板/连接器 [8][9] */
    { "uart", (1u << 0) | (1u << 3), 1u },
    /* SPI0=板载 NOR GD25Q127（P15，业务在用）；SPI1=显示板；SPI2=看门狗口；SPI3=下载口。
       控制器寄存器被业务驱动持有，BOOT 不做写型自检；
       芯片层 spi 表有 CYCLE_READ（SPCR/SPER/SFC 三项/TIMER0~2），故 RUN 保留只读基线比对 */
    { "spi", (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3), 0u },
    /* I2C0/1 经电平转换引出到连接器（P09 MCU_SYN_*） */
    { "i2c", (1u << 0) | (1u << 1), 1u },
    /* CAN0/CAN1 引出（P15） */
    { "can", (1u << 0) | (1u << 1), 1u },
    /* GMAC0/1 RGMII 引出到连接器，板上无 PHY（P13） */
    { "gmac", (1u << 0) | (1u << 1), 1u },
    /* PWM0~3 与 GPIO20~23 复用，串阻 33R/NC 默认不贴，且 GPIO22/23 网络用于
       PCIe 复位方向（P10/P14）：整组禁用，待硬件确认贴装后再放开 */
    { "pwm", 0x00000000u, 0u },
    /* SDIO1 与 NAND 复用引出（P09），装配介质 [待确认]：先只读 */
    { "sdio", (1u << 0), 0u },
    { "emmc", (1u << 0), 0u },
    { "hpet", (1u << 0), 1u },
    /* GPIO0~3 与 FPGA 直连（P18 B14~B17），业务/引导相关：BOOT 禁写 */
    { "node_gpio", (1u << 0), 0u },
    { "southbridge_gpio", (1u << 0), 1u },
};

/* DDR ECC：P12 画出 ECC 位颗粒组（U67）。
   [待确认] 装配状态与 bootloader x72 训练；确认前 present=0 */
static const diag_ecc_conf_t s_mcc201_ecc = {
    .present  = 0, /* TODO: 装配表确认后改 1 */
    .cnt_base = 0, /* 0 = 用 LS2K1500 芯片层默认寄存器基址 */
};

/* GMAC 通信：无 PHY，验收口径=内部回环 */
static const diag_gmac_comm_conf_t s_mcc201_gmac_comm = {
    .mode     = DIAG_GMAC_INTERNAL_LB,
    .ch       = 0,
    .phy_addr = DIAG_BOARD_NO_CH,
};

/* UART 通信：调试口 BOOT 内部环回；面板口只读监控业务流量 */
static const diag_uart_comm_conf_t s_mcc201_uart_comms[] = {
    { 0, DIAG_UART_INTERNAL_LB   },
    { 3, DIAG_UART_TRAFFIC_WATCH },
};

/* HPET 精度比对：HPET 主计数器 vs CSYSRTC，只读，无需 HPET 驱动 */
static const diag_hpet_cmp_conf_t s_mcc201_hpet_cmp = {
    .tol_ppm   = 50u,
    .window_us = 1000u,
};

/* CPU 时钟环回：板上无 PWM 环回走线，暂缺。
   若硬件按《可诊断性设计规范》补线，填 master/slave 通道即可启用
   static const diag_pwm_loop_conf_t s_mcc201_pwm_loop = {
       .master_ch = 0, .slave_ch = 1, .freq_hz = 1000000u, .tol_ppm = 200u,
   }; */

/* SPI NOR：U82 GD25Q127（16MB，P15）。诊断扇区必须落在参数区（USER_PARA）与
   固件镜像之外 [待确认分区表]；驱动钩子对接应用层 flash 驱动（阻塞忙等，仅上电阶段用），
   钩子接好前保持 NULL，该项自动禁用 */

static const diag_board_conf_t s_board_mcc201 = {
    .size          = sizeof(diag_board_conf_t),
    .version       = DIAG_BOARD_CONF_VERSION,

    .periphs       = s_mcc201_periphs,
    .periph_cnt    = sizeof(s_mcc201_periphs) / sizeof(s_mcc201_periphs[ 0 ]),

    .pwm_loop      = NULL, /* 无环回走线 */
    .spi_nor       = NULL, /* 钩子待接 flash 驱动 */
    .ecc           = &s_mcc201_ecc,
    .gmac_comm     = &s_mcc201_gmac_comm,
    .uart_comms    = s_mcc201_uart_comms,
    .uart_comm_cnt = sizeof(s_mcc201_uart_comms) / sizeof(s_mcc201_uart_comms[ 0 ]),
    .i2c_slaves    = NULL, /* 板上无本地 EEPROM/RTC，对端模块清单 [待业主提供] */
    .i2c_cnt       = 0,
    .gpio_pairs    = NULL, /* GPIO0~3↔FPGA 为单向引导/控制，不构成翻转-采样闭环 [待约定] */
    .gpio_cnt      = 0,
    .hpet_cmp      = &s_mcc201_hpet_cmp,
    .sdio_media    = DIAG_SDIO_NONE, /* 装配介质待确认 */
};

/* 满配板：九项扩展诊断前提全部具备，用于校验能力位推导 */
static const diag_board_conf_t *full_board(void)
{
    static const diag_periph_conf_t periphs[] = {
        { "uart", 0x00000003u, 1u }, /* 板上只有 UART0/1 */
        { "spi",  0x00000001u, 1u }, /* 只有 SPI0 */
        { "gmac", 0x00000003u, 0u }, /* 业务占用：BOOT 禁写（表内无 CYCLE_READ，RUN 也不排） */
        { "dma",  0x00000001u, 0u }, /* BOOT 禁写，但 version 有 CYCLE_READ：RUN 保留只读比对 */
        { "pwm",  0x00000000u, 0u }, /* 无环回走线：整组禁用 */
    };
    static const diag_pwm_loop_conf_t    pwm_loop = { 0u, 1u, 1000000u, 200u };
    static const diag_spiflash_conf_t    spi_nor
        = { 0u, 0u, 0x00F00000u, 4096u, stub_nor_erase, stub_nor_write, stub_nor_read, NULL };
    static const diag_ecc_conf_t         ecc = { 1u, 0u };
    static const diag_gmac_comm_conf_t   gmac_comm = { DIAG_GMAC_INTERNAL_LB, 0u, DIAG_BOARD_NO_CH };
    static const diag_uart_comm_conf_t   uart_comms[] = { { 0u, DIAG_UART_INTERNAL_LB } };
    static const diag_i2c_slave_t        i2c_slaves[] = { { 0u, 0x50u, 0x00u, 0xA5u, 0xFFu } };
    static const diag_gpio_pair_t        gpio_pairs[] = { { DIAG_GPIO_DEV_NODE, 0u, DIAG_GPIO_DEV_NODE, 1u } };
    static const diag_hpet_cmp_conf_t    hpet_cmp = { 50u, 1000u };
    static const diag_board_conf_t       board    = {
        sizeof(diag_board_conf_t), DIAG_BOARD_CONF_VERSION, periphs, 5, &pwm_loop, &spi_nor, &ecc,
        &gmac_comm, uart_comms, 1, i2c_slaves, 1, gpio_pairs, 1, &hpet_cmp, DIAG_SDIO_CARD
    };

    return &board;
}

int main(void)
{
    diag_port_t     port;
    diag_config_t   cfg;
    diag_run_stat_t st;
    int             err, i, rounds_seen = 0, windows = 0;
    uint32_t        ram_sum_before, ram_sum_after;

    printf("%s\n\n", diag_version());

    /* ---- 0. 装载端口 ---- */
    diag_sim_seed();

    memset(&port, 0, sizeof(port));
    port.now_us     = diag_port_now_us;
    port.crit_enter = diag_port_crit_enter;
    port.crit_exit  = diag_port_crit_exit;
    port.log        = diag_port_log;
    port.delay_us   = NULL;
    port.ram_base   = (uint64_t)(uintptr_t)g_ram_ws;
    port.ram_len    = RAM_WS_BYTES;
    port.rom_base   = (uint64_t)(uintptr_t)g_rom_ws;
    port.rom_len    = ROM_WS_BYTES;

    memset(&cfg, 0, sizeof(cfg));
    cfg.window_us           = 600u; /* 模拟主控周期空闲余量 */
    cfg.ram_bytes_per_slice = 512u;
    cfg.rom_bytes_per_slice = 4096u;
    cfg.group_mask          = DIAG_GRP_ALL;
    cfg.stop_on_error       = 0u;

    fill_ram_pattern();
    fill_rom_pattern();

    err = diag_init(&port, &cfg);
    printf("diag_init -> %d (%s)\n\n", err, diag_strerror(err));
    if (err != 0)
    {
        return 1;
    }
    print_plan("== 时间片规划（无板级裁剪，diag_init 之后确定）==");

    /* ---- A. 上电初始化阶段：全诊断 ---- */
    printf("== A. 上电全诊断 ==\n");
    err = diag_boot_diag();
    diag_run_status(&st);
    printf("  diag_boot_diag -> %d (%s)\n", err, diag_strerror(err));
    printf("  耗时 %llu us，外设写次数 %llu\n", (unsigned long long)st.boot_span_us,
           (unsigned long long)diag_sim_writes());
    CHECK(err == 0, "上电全诊断全部项通过");
    CHECK(diag_sim_writes() > 0, "上电阶段确实执行了读写型诊断（写 %llu 次）", (unsigned long long)diag_sim_writes());
    CHECK(diag_phase() == DIAG_PHASE_RUN, "上电完成后自动进入运行阶段");
    printf("\n");

    ram_sum_before = checksum(g_ram_ws, RAM_WS_BYTES);

    /* ---- B. 运行阶段：按时间片推进 ---- */
    printf("== B. 运行期时间片分步诊断 ==\n");
    diag_sim_clear_run_counters();

    for (i = 0; i < 400; i++)
    {
        err = diag_run_step();
        windows++;
        diag_run_status(&st);
        if (st.round_done)
        {
            rounds_seen++;
        }
        if (err != 0)
        {
            printf("  第 %d 次调度检出错误：%d (%s)，item=%s\n", i, err, diag_strerror(err), st.last_item);
            break;
        }
    }

    printf("  调度窗口 %d 次 -> 完成轮数 %d（平均每个窗口推进 %.2f 个时间片）\n", windows, rounds_seen,
           (double)rounds_seen * (double)st.slice_total / (double)windows);
    printf("  运行序列 %u 片/轮；最大单窗口 %llu us（时间窗 %u us）；超时间窗次数 %llu\n", st.slice_total,
           (unsigned long long)st.max_span_us, cfg.window_us, (unsigned long long)st.overrun);
    printf("  一整轮标称耗时 %u us，被切成 %u 片，每轮需跨 %d 个调度窗口\n", st.est_total_us, st.slice_total,
           (int)(st.est_total_us / cfg.window_us) + 1);

    CHECK(rounds_seen > 0, "至少完整跑完一轮运行期诊断（%d 轮）", rounds_seen);
    CHECK(diag_sim_run_writes() == 0, "运行阶段对外设写次数 = %llu（必须为 0）",
          (unsigned long long)diag_sim_run_writes());
    CHECK(diag_sim_run_reads() > 0, "运行阶段确有只读比对发生（读 %llu 次）",
          (unsigned long long)diag_sim_run_reads());
    CHECK(st.overrun == 0, "没有一次调度超出 window_us 时间窗（overrun=%llu）", (unsigned long long)st.overrun);
    CHECK(diag_write_blocked_count() == 0, "没有诊断项因写外设被门禁拦下（说明表配置未越界）");
    CHECK(diag_port_crit_depth() == 0, "临界区进出配对，无泄漏（depth=%d）", diag_port_crit_depth());

    ram_sum_after = checksum(g_ram_ws, RAM_WS_BYTES);
    CHECK(ram_sum_before == ram_sum_after, "RAM 分片诊断后工作区内容原样恢复（0x%08x）", ram_sum_after);
    printf("\n");

    /* ---- C. 门禁自检：运行阶段直接试图写外设 ---- */
    printf("== C. 运行阶段写门禁自检 ==\n");
    {
        const diag_reg_group_t *const *grp;
        uint32_t                n = 0;
        uint64_t                addr, before, after;

        grp  = diag_reg_groups(&n);
        addr = grp[ 0 ]->base(0) + grp[ 0 ]->regs->addr; /* 注册表首组 = dma 的 version 寄存器 */
        before = diag_sim_val(addr);

        /* 故意在 RUN 阶段调用库的写入口：应被 DIAG_WRITE 拦下，硬件模型看不到写 */
        writeb(0xAB, addr);

        after = diag_sim_val(addr);
        CHECK(after == before, "RUN 阶段写外设被拦截，寄存器值未变（0x%lx）", (unsigned long)after);
        CHECK(diag_write_blocked_count() == 1, "拦截计数 = %llu（应恰为 1）",
              (unsigned long long)diag_write_blocked_count());
        CHECK(diag_sim_run_writes() == 0, "硬件模型侧的运行期写次数仍为 0");
    }
    printf("\n");

    /* ---- D. 故障注入：常量区被篡改 ---- */
    printf("== D. 故障注入：运行期常量区被篡改 ==\n");
    g_rom_ws[ 128 ] ^= 0x01; /* 模拟位翻转 */
    {
        int found = 0;
        for (i = 0; i < 400; i++)
        {
            err = diag_run_step();
            windows++;
            if (err != 0)
            {
                found = err;
                break;
            }
        }
        CHECK(found == ERR_CONST_RAM, "运行期检出常量区 CRC 漂移：%d (%s)", found, diag_strerror(found));
    }
    printf("\n");

    print_item_stats();

    /* ---- E. 板级配置协商：裁剪 + 能力位 + 结构版本 ---- */
    printf("\n== E. 板级配置协商 ==\n");
    {
        const diag_board_conf_t *board = full_board();
        uint32_t                 n_before = 0, n_after = 0, i2, present = 0, absent = 0;
        const diag_item_info_t  *tbl;
        diag_board_conf_t        bad;
        int                      dma_idx = -1, gmac0_idx = -1, uart2_idx = -1, pwm0_idx = -1;

        diag_item_table(&n_before);

        memset(&cfg, 0, sizeof(cfg));
        cfg.window_us           = 600u;
        cfg.ram_bytes_per_slice = 512u;
        cfg.rom_bytes_per_slice = 4096u;
        cfg.group_mask          = DIAG_GRP_ALL;
        cfg.board               = board;
        err                     = diag_init(&port, &cfg);
        CHECK(err == 0, "带板级配置 diag_init 成功");

        /* uart 11->2（-9）、spi 4->1（-3）、pwm 6->0（-6）：共裁掉 18 片 */
        tbl = diag_item_table(&n_after);
        CHECK(n_before - n_after == 18, "通道裁剪生效：时间片 %u -> %u（应减 18）", n_before, n_after);
        for (i2 = 0; i2 < n_after; i2++)
        {
            if (strcmp(tbl[ i2 ].name, "dma") == 0)
            {
                dma_idx = (int)i2;
            }
            if (strcmp(tbl[ i2 ].name, "gmac0") == 0)
            {
                gmac0_idx = (int)i2;
            }
            if (strcmp(tbl[ i2 ].name, "uart2") == 0)
            {
                uart2_idx = (int)i2;
            }
            if (strncmp(tbl[ i2 ].name, "pwm", 3) == 0)
            {
                pwm0_idx = (int)i2;
            }
        }
        CHECK(uart2_idx < 0, "uart2 不在通道掩码内，已剔除");
        CHECK(pwm0_idx < 0, "pwm 组整组禁用，无时间片");
        CHECK((dma_idx >= 0) && (tbl[ dma_idx ].in_boot == 0) && (tbl[ dma_idx ].in_run == 1),
              "dma 业务占用：BOOT 排除(in_boot=%u)，RUN 因 CYCLE_READ 保留(in_run=%u)",
              (dma_idx >= 0) ? tbl[ dma_idx ].in_boot : 0xFF, (dma_idx >= 0) ? tbl[ dma_idx ].in_run : 0xFF);
        CHECK((gmac0_idx >= 0) && (tbl[ gmac0_idx ].in_boot == 0), "gmac0 BOOT 排除");

        CHECK(diag_board_features(&present, &absent) == 0, "能力协商可读");
        CHECK((present == DIAG_FEAT_ALL) && (absent == 0), "满配板：present=0x%03x absent=0x%03x", present, absent);

        /* 缺 PWM 环回与 SDIO 介质的板：对应能力位应为"缺失"而非报错 */
        bad              = *board;
        bad.pwm_loop     = NULL;
        bad.sdio_media   = DIAG_SDIO_NONE;
        cfg.board        = &bad;
        err              = diag_init(&port, &cfg);
        CHECK(err == 0, "缺件板 diag_init 成功（缺件不是错误）");
        (void)diag_board_features(&present, &absent);
        CHECK(((absent & (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SDIO_RW)) == (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SDIO_RW))
                  && ((present & (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SDIO_RW)) == 0),
              "缺件能力位标记正确：present=0x%03x absent=0x%03x", present, absent);

        /* 版本不符的结构必须拒绝，且不破坏已装载状态 */
        bad           = *board;
        bad.version   = DIAG_BOARD_CONF_VERSION + 1u;
        cfg.board     = &bad;
        err           = diag_init(&port, &cfg);
        CHECK(err == ERR_DIAG_PARAM, "结构版本不符被拒：%d (%s)", err, diag_strerror(err));
    }
    printf("\n");

    /* ---- F. 参考板卡：MCC201 实配下的时间片与能力 ---- */
    printf("== F. MCC201 主控板实配 ==\n");
    {
        uint32_t present = 0, absent = 0;

        memset(&cfg, 0, sizeof(cfg));
        cfg.window_us     = 600u;
        cfg.ram_bytes_per_slice = 512u;
        cfg.rom_bytes_per_slice = 4096u;
        cfg.group_mask    = DIAG_GRP_ALL;
        cfg.board         = &s_board_mcc201;
        err               = diag_init(&port, &cfg);
        CHECK(err == 0, "MCC201 板级配置 diag_init 成功");

        print_plan("  -- 时间片规划 --");
        (void)diag_board_features(&present, &absent);
        printf("  能力位 present=0x%03x absent=0x%03x\n", present, absent);
        printf("  缺失项均为禁用（PWM 环回未走线 / SPI NOR 钩子未接 / ECC 装配待确认 / SDIO 介质待确认 / I2C 与 GPIO 对端清单待提供）\n");
        CHECK((present & DIAG_FEAT_GMAC_COMM) && (present & DIAG_FEAT_UART_COMM) && (present & DIAG_FEAT_HPET_CMP),
              "GMAC 内部回环 + UART 通信 + HPET 比对具备");
        CHECK((absent & (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SPI_NOR | DIAG_FEAT_DDR_ECC | DIAG_FEAT_SDIO_RW)) ==
                  (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SPI_NOR | DIAG_FEAT_DDR_ECC | DIAG_FEAT_SDIO_RW),
              "未确认项按缺失处理");
        CHECK(diag_board() == &s_board_mcc201, "diag_board() 回读当前绑定的板级配置");
    }
    printf("\n");

    printf("\n结果：%s（失败项 %d）\n", (g_fail == 0) ? "全部通过" : "存在失败", g_fail);
    return (g_fail == 0) ? 0 : 1;
}
