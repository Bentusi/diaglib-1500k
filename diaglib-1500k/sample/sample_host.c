/**************************************************************************************************
 * Filename:   sample_host.c
 * Purpose:    diaglib-1500k 的可运行示例 + 回归自检（主机模拟，无需 2K1500 板卡）。
 *
 *             演示两条使用路径：
 *               A. 上电初始化阶段：diag_boot_diag() 一次性跑完全部诊断项；
 *               B. 运行阶段：模拟 15ms 主控周期，在每个周期的空闲窗口里调用
 *                  diag_run_step()，按时间片推进分步诊断。
 *
 *             并校验四条约束：
 *               1) 运行阶段对外设的写次数为 0（硬件模型独立计数）；
 *               2) 单次调度窗口不超过配置的 window_us；
 *               3) RAM 分片诊断在"备份-改写-恢复"后工作区内容不变；
 *               4) 故障注入能被运行阶段检出（常量区被篡改 → ERR_CONST_RAM）。
 *
 * build:      make -C build-host && ./build-host/sample_host
 *             或 cmake -S . -B build-host -DDIAG_HOST_SIM=ON && cmake --build build-host
 **************************************************************************************************/

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "diaglib/diag_api.h"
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

/* CRC 用于校验"诊断跑完之后工作区内容原样恢复" */
static uint32_t checksum(const uint8_t *p, uint32_t len)
{
    uint32_t sum = 0;
    for (uint32_t i = 0; i < len; i++)
    {
        sum = sum * 131u + p[ i ];
    }
    return sum;
}

static void print_plan(void)
{
    const diag_item_info_t *tbl;
    uint32_t                n = 0, i;
    uint32_t                run_cnt = 0, boot_cnt = 0, est_sum = 0;

    tbl = diag_item_table(&n);
    printf("== 时间片规划（diag_init 之后确定）==\n");
    printf("  时间片总数 = %u\n", n);
    for (i = 0; i < n; i++)
    {
        if (tbl[ i ].in_run)
        {
            run_cnt++;
        }
        if (tbl[ i ].boot_only)
        {
            boot_cnt++;
        }
        est_sum += tbl[ i ].est_us;
    }
    printf("  参与运行期分片 = %u，仅上电执行 = %u，标称单轮总耗时 = %u us\n", run_cnt, boot_cnt, est_sum);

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

/* ---- E 段用：板级配置的 SPI NOR 钩子占位（只验证协商，不真正读写）---- */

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

int main(void)
{
    diag_port_t   port;
    diag_config_t cfg;
    diag_run_stat_t st;
    int           err, i, rounds_seen = 0, windows = 0;
    uint32_t      ram_sum_before, ram_sum_after;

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
    print_plan();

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
        const diag_reg_group_t *grp;
        uint32_t                n = 0;
        uint64_t                addr, before, after;

        grp = diag_reg_groups(&n);
        addr = grp[ 0 ].base(0) + grp[ 0 ].regs->addr; /* 取 dma version 寄存器 */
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

    /* ---- 汇总 ---- */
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

    /* ---- E. 板级配置协商 ---- */
    printf("\n== E. 板级配置协商 ==\n");
    {
        static const diag_periph_conf_t periphs[] = {
            { "uart", 0x00000003u, 1u }, /* 板上只有 UART0/1 */
            { "spi",  0x00000001u, 1u }, /* 只有 SPI0 */
            { "gmac", 0x00000003u, 0u }, /* 业务占用：BOOT 禁写（表内无 CYCLE_READ，RUN 也不排） */
            { "dma",  0x00000001u, 0u }, /* BOOT 禁写，但 version 有 CYCLE_READ：RUN 保留只读比对 */
            { "pwm",  0x00000000u, 0u }, /* 无环回走线：整组禁用 */
        };
        static const diag_pwm_loop_conf_t pwm_loop = { 0u, 1u, 1000000u, 200u };
        static const diag_spiflash_conf_t spi_nor  = {
            0u, 0u, 0x00F00000u, 4096u, stub_nor_erase, stub_nor_write, stub_nor_read, NULL
        };
        static const diag_ecc_conf_t ecc = { 1u, 0u };
        static const diag_gmac_comm_conf_t gmac_comm
            = { DIAG_GMAC_INTERNAL_LB, 0u, DIAG_BOARD_NO_CH };
        static const diag_uart_comm_conf_t uart_comms[] = { { 0u, DIAG_UART_INTERNAL_LB } };
        static const diag_i2c_slave_t i2c_slaves[] = { { 0u, 0x50u, 0x00u, 0xA5u, 0xFFu } };
        static const diag_gpio_pair_t gpio_pairs[]
            = { { DIAG_GPIO_DEV_NODE, 0u, DIAG_GPIO_DEV_NODE, 1u } };
        static const diag_hpet_cmp_conf_t hpet_cmp = { 50u, 1000u };
        static const diag_board_conf_t board = {
            sizeof(diag_board_conf_t), DIAG_BOARD_CONF_VERSION, periphs, 5, &pwm_loop, &spi_nor, &ecc,
            &gmac_comm, uart_comms, 1, i2c_slaves, 1, gpio_pairs, 1, &hpet_cmp, DIAG_SDIO_CARD
        };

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
        cfg.board               = &board;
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
        bad   = board;
        bad.pwm_loop = NULL;
        bad.sdio_media = DIAG_SDIO_NONE;
        cfg.board = &bad;
        err       = diag_init(&port, &cfg);
        CHECK(err == 0, "缺件板 diag_init 成功（缺件不是错误）");
        (void)diag_board_features(&present, &absent);
        CHECK(((absent & (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SDIO_RW))
               == (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SDIO_RW))
                  && ((present & (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SDIO_RW)) == 0),
              "缺件能力位标记正确：present=0x%03x absent=0x%03x", present, absent);

        /* 版本不符的结构必须拒绝，且不破坏已装载状态 */
        bad     = board;
        bad.version = DIAG_BOARD_CONF_VERSION + 1u;
        cfg.board   = &bad;
        err         = diag_init(&port, &cfg);
        CHECK(err == ERR_DIAG_PARAM, "结构版本不符被拒：%d (%s)", err, diag_strerror(err));
    }
    printf("\n");

    printf("\n结果：%s（失败项 %d）\n", (g_fail == 0) ? "全部通过" : "存在失败", g_fail);
    return (g_fail == 0) ? 0 : 1;
}
