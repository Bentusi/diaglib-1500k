/**************************************************************************************************
 * Filename:   main_host.c
 * Purpose:    诊断库的主机应用示例：无需 LS2K1500 板卡，在 PC 上用模拟硬件完整走一遍
 *             “上电全范围诊断 + 运行期周期诊断”。阅读本文件即可理解库的正确调用顺序。
 *
 *             读者定位：第一次接触本诊断库的开发人员。建议按下面顺序读：
 *               1) 先看文件末尾 main() 里的五步流程（准备模拟硬件 -> 组装端口/配置 ->
 *                  diag_init -> diag_boot_diag -> 周期调用 diag_run_step）；
 *               2) 再看 app_board_conf() / setup_port() / setup_config()：
 *                  分别回答“这块板子上有什么”“库从外部需要什么”“库按什么节奏跑”；
 *               3) 最后看结果如何读取：diag_run_status() 给出进度/耗时/错误，
 *                  diag_item_stat_at() 给出单个诊断项的累计执行情况。
 *
 *             为什么主机模拟跑出来的结果可以代表板端：
 *               port/host/diag_sim.c 先按芯片层寄存器表铺一份“上电后的完美硬件”，
 *               再给 UART/PWM/I2C/GPIO/GMAC/HPET/ECC/介质挂行为模型，使功能级回环诊断
 *               真的把数据走一圈（而不是读写几个空地址）。库代码与板端完全相同，
 *               差异只在 DIAG_HOST_SIM 下把 readx/writex 转发到了主机访问模型。
 *
 *             两个阶段（这是库最重要的使用约定）：
 *               - 上电阶段 diag_boot_diag()：业务启动前只调一次。允许对寄存器做“写模板再恢复”
 *                 的写型自检，耗时以百 ms 计，不受单次时间窗限制。
 *               - 运行阶段 diag_run_step()：业务跑起来后，每个主控周期空闲时调一次。
 *                 只读、每次不超过 window_us，把所有运行期诊断项按时间片逐步走一遍；
 *                 一轮走完自动从头开始，持续监测。
 *
 * build:      make -f Makefile.host host
 *             ./build-host/diag_host_app
 * 合同需求:   需求验收演示：R2.1~R2.3/R3.1/R5.1（上电全量与运行期只读分片）；
 *             R1.2/R4.1/R4.2/R5.2/R6.2/R7.2/R7.3/R8.2/R8.3/R9.2/R10.2/R11.2/R12.2（功能级回环）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "diaglib/diag_api.h"
#include "diaglib/diag_config.h"
#include "../port/host/diag_sim.h"

/* ---- 主机模拟用的诊断工作区参数 ----
 * 上板时这两段内存由链接脚本的独占段提供（见 port/diag_port_template.c），
 * 主机环境用静态数组模拟。长度必须是 8 的倍数，RAM 区还需不小于单片上限。 */
#define RAM_WS_BYTES (16u * 1024u) /* RAM 诊断工作区：上电全扫 + 运行期分片轮转 */
#define ROM_WS_BYTES (8u * 1024u)  /* 常量区监测范围：上电建 CRC 基准，运行期只读比对 */

/* 应用演示跑多少轮运行期诊断。实际产品通常长期运行，这里给有限轮数方便观察和退出。 */
#define APP_RUN_ROUNDS (3u)
/* 防止模拟异常时死循环的窗口数上限：每调用一次 diag_run_step() 算一个窗口 */
#define APP_MAX_WINDOWS (10000u)

/* ---- 满配板功能诊断用到的模拟内存区 ----
 * 真实目标机必须换成业务预留的“物理非缓存、DMA 可达、诊断独占”段；
 * 0x24000000 落在主机 PCIe 设备号 4 的窗口里，模拟模型未给该设备建寄存器表，可安全占用。 */
#define SIM_GMAC_DESC_BASE (TO_UNCAC(0x24000000ULL))
#define SIM_GMAC_BUF_BASE  (TO_UNCAC(0x24001000ULL))

static uint8_t g_ram_ws[ RAM_WS_BYTES ];
static uint8_t g_rom_ws[ ROM_WS_BYTES ];

/*
 * 诊断开始前把工作区填成确定内容，原因有两点：
 *   1) RAM 工作区是库唯一允许改写的内存区（备份-改写-恢复）。先填入类似业务数据的图案，
 *      扫描和分片诊断才会在“有内容”的内存上验证恢复能力，而不是对着全 0 内存走过场；
 *   2) ROM 区在上电阶段会被算 CRC 作为基准，先填好内容再建基准，运行期比对才有意义。
 * 板端的 RAM/ROM 区由链接脚本给出现有内容，不需要这一步。
 */
static void fill_workspaces(void)
{
    uint32_t i;

    for (i = 0; i < RAM_WS_BYTES; i++)
    {
        g_ram_ws[ i ] = (uint8_t)(i ^ (i >> 3));
    }
    for (i = 0; i < ROM_WS_BYTES; i++)
    {
        g_rom_ws[ i ] = (uint8_t)(i * 7u + 3u);
    }
}

/*
 * 板级配置回答：“这块板子上到底接了哪些外设、哪些被业务占用、各项功能诊断的硬件前提是否具备”。
 * 主机模拟给出一块“满配板”，十项功能级诊断的前提全部具备，这样示例能够覆盖库的全部能力：
 *   - periphs：按组裁剪通道，并声明 BOOT 阶段是否允许对这些外设做写型自检；
 *   - pwm_loop / uart_comms / i2c_slaves / gpio_pairs：环回诊断的激励与采样对象；
 *   - spi_nor / sdio_media / emmc_media：介质读写钩子（主机里由 sim_* 模拟实现）；
 *   - ecc / gmac_comm / hpet_cmp：计数寄存器、DMA 描述符与频率基准。
 * 真实板卡应按原理图逐项填写（port/board_template_conf.c 是开发板默认满配模板，可直接复制改表）；
 * 缺项或未确认项的语义是“禁用该诊断”，不算诊断错误。
 */
static const diag_board_conf_t *app_board_conf(void)
{
    /*
     * 外设裁剪：每行 组名、通道位图、BOOT 写许可。
     * 注意 gmac/dma 把写许可设为 0：示例把它们当作已被业务占用的外设，
     * 所以上电阶段不对其写模板；dma 的 version 仍带周期读标记，运行期继续只读比对。
     * 其余出现在环回诊断里的 PWM/SPI/UART 必须允许 BOOT 写，否则功能项会因前提缺失禁用。
     */
    static const diag_periph_conf_t periphs[] = {
        { "uart", 0x00000003u, 1u }, /* 板上只有 UART0/1，BOOT 允许写型自检 */
        { "spi",  0x00000001u, 1u }, /* 只有 SPI0 */
        { "gmac", 0x00000003u, 0u }, /* 业务占用：BOOT 禁写（表内无 CYCLE_READ，RUN 也不排） */
        { "dma",  0x00000001u, 0u }, /* BOOT 禁写，但 version 有 CYCLE_READ：RUN 保留只读比对 */
        /* 环回用到的 PWM0/1 必须允许 BOOT 写：功能项要改 ctrl（EN/CAPTE）与 full/low。 */
        { "pwm",  0x00000003u, 1u },
    };
    /* 判定为周期锁存模式（手册 §17.4.2）：期望值 = src_clk_hz/freq_hz = 100000 时钟数，
       门控 2ms 覆盖 2 个周期；主机演示把容差放宽到 20000ppm，上板后按实测收严。 */
    static const diag_pwm_loop_conf_t pwm_loop = { .master_ch  = 0u,
                                                   .slave_ch   = 1u,
                                                   .freq_hz    = 1000u,
                                                   .tol_ppm    = 20000u,
                                                   .src_clk_hz = 100000000u,
                                                   .gate_us    = 2000u };
    /* 诊断扇区取模拟 NOR 末尾两个 4KB 扇区；真实板卡必须避开参数区与固件区 */
    static const diag_spiflash_conf_t spi_nor = { .bus_ch    = 0u,
                                                  .cs        = 0u,
                                                  .diag_base = 0x0000E000u,
                                                  .diag_len  = 8192u,
                                                  .blk_len   = DIAG_SPI_NOR_DEF_BLK,
                                                  .erase     = sim_nor_erase,
                                                  .write     = sim_nor_write,
                                                  .read      = sim_nor_read,
                                                  .delay_ms  = sim_nor_delay_ms };
    static const diag_ecc_conf_t      ecc
        = { .present = 1u, .cnt_base = DIAG_SIM_DDR_ECC_BASE, .ce_warn = 0u };
    static const diag_gmac_comm_conf_t gmac_comm = { .mode      = DIAG_GMAC_INTERNAL_LB,
                                                     .ch        = 0u,
                                                     .phy_addr  = DIAG_BOARD_NO_CH,
                                                     .desc_base = SIM_GMAC_DESC_BASE,
                                                     .desc_cnt  = DIAG_GMAC_DEF_DESC_CNT,
                                                     .buf_base  = SIM_GMAC_BUF_BASE,
                                                     .buf_len   = DIAG_GMAC_DEF_BUF_LEN };
    static const diag_uart_comm_conf_t uart_comms[] = { { 0u, DIAG_UART_INTERNAL_LB },
                                                        { 1u, DIAG_UART_TRAFFIC_WATCH } };
    static const diag_i2c_slave_t      i2c_slaves[] = { { 0u, 0x50u, 0x00u, 0xA5u, 0xFFu } };
    static const diag_gpio_pair_t      gpio_pairs[]
        = { { DIAG_GPIO_DEV_NODE, 0u, DIAG_GPIO_DEV_NODE, 1u } };
    static const diag_hpet_cmp_conf_t hpet_cmp = { .cnt_hz = DIAG_HPET_CNT_DEF_HZ, .tol_ppm = 20000u, .window_us = 1000u };
    static const diag_media_conf_t    sdio_media = { .ch         = 0u,
                                                     .diag_base  = 0x00001000u,
                                                     .diag_len   = 1024u,
                                                     .blk_len    = DIAG_MEDIA_DEF_BLK,
                                                     .write      = sim_media_write,
                                                     .read       = sim_media_read,
                                                     .delay_ms   = sim_media_delay_ms };
    static const diag_media_conf_t    emmc_media = { .ch         = 0u,
                                                     .diag_base  = 0x00002000u,
                                                     .diag_len   = 1024u,
                                                     .blk_len    = DIAG_MEDIA_DEF_BLK,
                                                     .write      = sim_media_write,
                                                     .read       = sim_media_read,
                                                     .delay_ms   = sim_media_delay_ms };
    /*
     * 板级配置总表：size/version 放在最前面供库校验结构版本（只能尾部追加字段）。
     * 各项指针与计数必须成对填写；uart_comms 是一组“通道+工作模式”，
     * 这里 UART0 做内部环回验证收发通路，UART1 只做运行期线路状态监测。
     * 所有参数都是主机模拟值，真实板卡必须按原理图和驱动能力重填。
     */
    static const diag_board_conf_t    board      = {
        .size          = sizeof(diag_board_conf_t),
        .version       = DIAG_BOARD_CONF_VERSION,
        .periphs       = periphs,
        .periph_cnt    = sizeof(periphs) / sizeof(periphs[ 0 ]),
        .pwm_loop      = &pwm_loop,
        .spi_nor       = &spi_nor,
        .ecc           = &ecc,
        .gmac_comm     = &gmac_comm,
        .uart_comms    = uart_comms,
        .uart_comm_cnt = sizeof(uart_comms) / sizeof(uart_comms[ 0 ]),
        .i2c_slaves    = i2c_slaves,
        .i2c_cnt       = sizeof(i2c_slaves) / sizeof(i2c_slaves[ 0 ]),
        .gpio_pairs    = gpio_pairs,
        .gpio_cnt      = sizeof(gpio_pairs) / sizeof(gpio_pairs[ 0 ]),
        .hpet_cmp      = &hpet_cmp,
        .sdio_media    = &sdio_media,
        .emmc_media    = &emmc_media,
    };

    return &board;
}

/*
 * 移植层 port 是诊断库与外部世界的唯一接线柱：
 *   - now_us：单调微秒时钟。库用它核算每个时间片的耗时、决定时间窗何时收口，
 *     HPET 精度诊断也拿它当“软件时基”做比对，所以必须单调不回退；
 *   - crit_enter / crit_exit：关/开全局中断。每个时间片都被这一对调用完整包裹，
 *     防止寄存器“写模板-恢复”或 RAM“备份-改写-恢复”的中间状态被中断服务/其它任务看到；
 *   - ram_base/len、rom_base/len：诊断独占区，必须与业务数据分开（库只读写这两段）；
 *   - delay_us：功能级诊断“发激励后等待响应”的硬前提；主机模型里它推进虚拟时间，
 *     板端是 rdtime.d 忙等。为 NULL 时依赖等待的功能项会自动禁用；
 *   - log：库内失败日志输出，可为 NULL（静默）。主机模型下设环境变量 DIAG_VERBOSE=1 才打印。
 */
static void setup_port(diag_port_t *port)
{
    (void)memset(port, 0, sizeof(*port));
    port->now_us     = diag_port_now_us;
    port->crit_enter = diag_port_crit_enter;
    port->crit_exit  = diag_port_crit_exit;
    port->log        = diag_port_log;
    port->delay_us   = diag_port_delay_us;
    port->ram_base   = (uint64_t)(uintptr_t)g_ram_ws;
    port->ram_len    = RAM_WS_BYTES;
    port->rom_base   = (uint64_t)(uintptr_t)g_rom_ws;
    port->rom_len    = ROM_WS_BYTES;
}

/*
 * 运行层配置决定“库按什么节奏跑”：
 *   - window_us：单次 diag_run_step() 允许占用的最大时间。主机模拟按访问次数计费，
 *     因此窗口切分在主机上也是真实生效的；示例取 1000us，上板后按实测 max_span_us 收紧；
 *   - ram_bytes_per_slice / rom_bytes_per_slice：单片字节数（8 的倍数），
 *     决定 RAM/ROM 扫描被切成多少片、每片大约耗时多久；
 *   - group_mask：参与诊断的分组位图，示例全开；
 *   - stop_on_error：上电诊断遇到错误是否立即停止。示例=0，一次跑完全部项拿到完整故障清单；
 *   - board：上面填好的板级配置，负责通道裁剪和能力协商。
 */
static void setup_config(diag_config_t *cfg, const diag_board_conf_t *board)
{
    (void)memset(cfg, 0, sizeof(*cfg));
    cfg->window_us           = 1000u;
    cfg->ram_bytes_per_slice = 512u;
    cfg->rom_bytes_per_slice = 4096u;
    cfg->group_mask          = DIAG_GRP_ALL;
    cfg->stop_on_error       = 0u;
    cfg->board               = board;
}

/* 打印 diag_init() 之后的时间片规划：让读者看清“上电跑哪些、运行期每轮跑哪些” */
/*
 * 打印时间片规划：in_boot=1 的片上电阶段执行，in_run=1 的片运行阶段每轮执行；
 * 只上电（boot_only）的片通常是写型寄存器自检，运行阶段禁止执行。
 * est_us 是调度器按访问次数和寄存器个数估算的预计耗时，仅用于规划参考。
 */
static void print_plan(void)
{
    const diag_item_info_t *tbl;
    uint32_t                n = 0, i;
    uint32_t                boot_cnt = 0, run_cnt = 0, boot_only_cnt = 0, est_sum = 0;

    tbl = diag_item_table(&n);
    for (i = 0; i < n; i++)
    {
        if (tbl[ i ].in_boot)
        {
            boot_cnt++;
        }
        if (tbl[ i ].in_run)
        {
            run_cnt++;
            est_sum += tbl[ i ].est_us;
        }
        if (tbl[ i ].in_boot && !tbl[ i ].in_run)
        {
            boot_only_cnt++;
        }
    }
    printf("时间片规划：共 %u 片；上电阶段执行 %u 片（其中 %u 片仅上电），运行期每轮 %u 片，预计一轮 %u us\n", n,
           boot_cnt, boot_only_cnt, run_cnt, est_sum);
    printf("  （上电阶段会执行所有 in_boot=1 的片；运行阶段只执行 in_run=1 的片，并且严格只读）\n");
    for (i = 0; i < n; i++)
    {
        printf("  - %-18s 上电=%u 运行=%u 仅上电=%u 类别=%u 预计=%uus\n", tbl[ i ].name, tbl[ i ].in_boot, tbl[ i ].in_run,
               tbl[ i ].boot_only, tbl[ i ].kind, tbl[ i ].est_us);
    }
}

/* 打印出过错的诊断项，便于定位上电失败原因（正常时不会输出） */
static void print_failed_items(void)
{
    diag_item_stat_t        stat;
    const diag_item_info_t *tbl;
    uint32_t                n = 0, i;

    tbl = diag_item_table(&n);
    for (i = 0; i < n; i++)
    {
        if ((diag_item_stat_at(i, &stat) == 0) && (stat.errors != 0u))
        {
            printf("  [FAIL] %-18s runs=%u errors=%u last=%d (%s) max=%llu us\n", tbl[ i ].name, stat.runs,
                   stat.errors, stat.last_err, diag_strerror(stat.last_err), (unsigned long long)stat.max_us);
        }
    }
}

/*
 * 主机应用主流程：
 *   1) 铺设模拟硬件并挂行为模型；2) 组装 port 与配置；3) diag_init 展开时间片；
 *   4) 上电全范围诊断；5) 循环调用 diag_run_step 模拟主控周期并核对只读/时间窗约束。
 * 返回值 0 表示完整跑满指定轮数且没有违反任何硬约束，非 0 便于脚本判断。
 */
int main(void)
{
    diag_port_t              port;
    diag_config_t            cfg;
    const diag_board_conf_t *board;
    diag_run_stat_t          st;
    uint32_t                 window, reported_errors = 0;
    int                      err, run_err = 0;

    printf("%s\n\n", diag_version());

    /* ---- 第 1 步：准备模拟硬件 ----
       diag_sim_seed() 按寄存器表铺出“上电后的完美硬件”，必须在 diag_init() 之前调用；
       diag_sim_wire_board() 再按板级配置给用到的数据通路挂行为模型，这样功能级回环
       （UART 自发自收、GMAC 内部回环等）才有真实的收发响应。 */
    diag_sim_seed();
    board = app_board_conf();
    diag_sim_wire_board(board);
    fill_workspaces();

    /* ---- 第 2 步：组装移植层端口与运行/板级配置 ---- */
    setup_port(&port);
    setup_config(&cfg, board);

    /* ---- 第 3 步：装载诊断库 ----
       diag_init() 校验端口与配置、绑定板级配置并展开时间片表。
       失败时（返回负值）库不会进入诊断阶段，原已装载的配置也不会被破坏。 */
    err = diag_init(&port, &cfg);
    if (err != 0)
    {
        printf("diag_init 失败：%d (%s)，请检查 port 与配置参数\n", err, diag_strerror(err));
        return 1;
    }
    {
        uint32_t present = 0, absent = 0;

        (void)diag_board_features(&present, &absent);
        printf("板级能力协商：present=0x%03x absent=0x%03x\n", present, absent);
        printf("  （present=硬件前提已具备；absent=缺失/未确认，对应诊断自动禁用，不算诊断错误）\n");
    }
    print_plan();
    printf("\n");

    /* ---- 第 4 步：上电全范围诊断 ----
       只允许在业务启动前调用。此时库处于 DIAG_PHASE_BOOT，允许对寄存器写诊断模板并恢复；
       函数内部按建表顺序执行全部上电时间片，返回第一个错误码（stop_on_error=0 时会继续跑完）。 */
    printf("== 上电全范围诊断 (diag_boot_diag) ==\n");
    err = diag_boot_diag();
    diag_run_status(&st);
    printf("结果：%s（首错 %d: %s），总耗时 %llu us\n", (err == 0) ? "全部通过" : "存在故障", err, diag_strerror(err),
           (unsigned long long)st.boot_span_us);
    if (err != 0)
    {
        print_failed_items();
        /* 上电失败说明硬件或板级配置有问题；示例直接返回，实际工程可上报后继续运行期监测。 */
        return 1;
    }
    printf("上电完成后自动进入运行阶段，后续对外设寄存器只读不允许写\n\n");

    /* ---- 第 5 步：运行期周期诊断 ----
       真实工程把 diag_run_step() 放在主控周期的空闲钩子里（每周期调用一次）；
       每次只执行时间窗内的若干时间片，没有任何写入，一轮走完后自动从头再来。
       主机这里用一个 for 循环模拟“主控周期”，跑满 APP_RUN_ROUNDS 轮后退出。 */
    printf("== 运行期周期诊断 (diag_run_step，每个窗口视为一个主控周期) ==\n");
    diag_sim_clear_run_counters();

    for (window = 1; window <= APP_MAX_WINDOWS; window++)
    {
        err = diag_run_step();
        diag_run_status(&st);

        if (err != 0)
        {
            if (run_err == 0)
            {
                run_err = err;
            }
            /* 同一窗口可能有多项出错：按库累计的错误次数做去重，避免每个周期刷屏 */
            if (st.errors != reported_errors)
            {
                reported_errors = st.errors;
                printf("  [窗口 %u] 检出故障：%s -> %d (%s)，累计错误 %u\n", window, st.last_item, err,
                       diag_strerror(err), st.errors);
            }
        }
        if (st.round_done)
        {
            printf("  [窗口 %u] 完成第 %u 轮（本轮 %u 片，当前最大单窗口 %llu us）\n", window, st.rounds,
                   st.slice_total, (unsigned long long)st.max_span_us);
            if (st.rounds >= APP_RUN_ROUNDS)
            {
                break;
            }
        }
    }

    if (st.rounds < APP_RUN_ROUNDS)
    {
        printf("运行期在 %u 个窗口内没有完成 %u 轮（只完成 %u 轮），请检查时间窗与诊断项配置\n", APP_MAX_WINDOWS,
               APP_RUN_ROUNDS, st.rounds);
        return 1;
    }

    /* 运行期硬约束核对：读结果，不修改任何诊断状态 */
    printf("\n运行期汇总：\n");
    printf("  完成轮数 = %u，每轮时间片 = %u，当前当前位置 = %u\n", st.rounds, st.slice_total, st.slice_pos);
    printf("  单窗口实测最大占用 = %llu us（配置 window_us = %u us），超窗次数 = %llu\n",
           (unsigned long long)st.max_span_us, cfg.window_us, (unsigned long long)st.overrun);
    printf("  运行期只读约束：硬件模型收到外设写 = %llu 次（必须 0），写保护拦截 = %llu 次（必须 0）\n",
           (unsigned long long)diag_sim_run_writes(), (unsigned long long)diag_write_blocked_count());
    printf("  运行期只读访问次数 = %llu，临界区剩余嵌套深度 = %d（必须 0）\n",
           (unsigned long long)diag_sim_run_reads(), diag_port_crit_depth());

    if ((run_err != 0) || (st.overrun != 0) || (diag_sim_run_writes() != 0) || (diag_write_blocked_count() != 0) ||
        (diag_port_crit_depth() != 0))
    {
        printf("\n结果：存在异常（首错 %d: %s）\n", run_err, diag_strerror(run_err));
        return 1;
    }
    printf("\n结果：全部通过\n");
    return 0;
}
