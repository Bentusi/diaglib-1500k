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
 *               5) 板级配置只做裁剪与能力协商：缺件 = 禁用，不算诊断错误；
 *               6) 每一项功能级诊断（G 段）都要同时被证明两件事：
 *                  通路完好时判"通过"、把这条通路人为弄坏时判"失败"并给出对应错误码。
 *                  只有前者说明不了诊断不是恒真的，只有后者说明不了它不误报。
 *               7) 接口误用必须被拒（H 段）：非法端口/配置返回 ERR_DIAG_*，
 *                  且被拒的 diag_init 不得破坏上一个已装载的配置；
 *               8) 一整轮的每个运行期时间片都必须真的被执行到，重复上电幂等（I 段）；
 *               9) 每个错误码都要有可读描述，越界码不得越界读表（J 段）。
 *
 * build:      make -f Makefile.host test  /  ./build-host/diag_demo
 *             回归另两轮：make -f Makefile.host san（ASan+UBSan）、make -f Makefile.host strict（窄化告警）
 *             或 cmake -S . -B build-host -DDIAG_HOST_SIM=ON && cmake --build build-host
 * 合同需求:   需求验收演示：A/B/C/D/F 段覆盖 R2.1~R2.3、R3.1、R5.1；G 段覆盖 R1.2/R4.1/R4.2/R5.2/R6.2/R7.2/R7.3/R8.2/R8.3/R9.2/R10.2/R11.2/R12.2 的数据回环与故障注入；H 段验证交付-2 的移植接口契约（非法配置一律被拒），I 段验证交付-1 的调度契约（一轮全覆盖 + 时间窗预算）；J 段验证对外错误码表自洽
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "diaglib/diag_api.h"
#include "diaglib/diag_config.h"
#include "diaglib/diag_io.h" /* 门禁自检需要直接用 writeb */
#include "diaglib/peripheral_reg.h"
#include "diaglib/ram_diag.h" /* 工作区参数自检是公开接口，负向用例需要直接调用 */
#include "diaglib/errno_diag.h"
#include "../port/host/diag_sim.h"
#include "../src/feat/diag_feat.h" /* 功能级诊断的自观测接口（计数、探测数） */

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

/* ---- 满配板用：主机模拟里的诊断独占内存 ----
   真实目标机必须换成"业务不用的物理非缓存段"（见 diag_feat_gmac.c 的硬件前提 1/5）。
   0x24000000 落在 PCIe 设备号 4 的窗口里，主机模型未给该设备建任何寄存器表，可安全占用。 */
#define SIM_GMAC_DESC_BASE (TO_UNCAC(0x24000000ULL))
#define SIM_GMAC_BUF_BASE  (TO_UNCAC(0x24001000ULL))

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

/* GMAC 通信：无 PHY，验收口径=内部回环。
   描述符环与报文缓冲取自业务预留的非缓存内存池（[待确认] 具体段），必须与收发队列不重叠 */
static const diag_gmac_comm_conf_t s_mcc201_gmac_comm = {
    .mode      = DIAG_GMAC_INTERNAL_LB,
    .ch        = 0,
    .phy_addr  = DIAG_BOARD_NO_CH,
    .desc_base = SIM_GMAC_DESC_BASE,
    .desc_cnt  = DIAG_GMAC_DEF_DESC_CNT,
    .buf_base  = SIM_GMAC_BUF_BASE,
    .buf_len   = DIAG_GMAC_DEF_BUF_LEN,
};

/* UART 通信：调试口 BOOT 内部环回；面板口只读监控业务流量 */
static const diag_uart_comm_conf_t s_mcc201_uart_comms[] = {
    { 0, DIAG_UART_INTERNAL_LB   },
    { 3, DIAG_UART_TRAFFIC_WATCH },
};

/* HPET 精度比对：HPET 主计数器 vs 移植层时基，只读，无需 HPET 驱动。
   cnt_hz 按南桥典型 100MHz 填，随板级时钟树确认；tol_ppm 取晶振+时钟树容差的工程值 */
static const diag_hpet_cmp_conf_t s_mcc201_hpet_cmp = {
    .cnt_hz    = DIAG_HPET_CNT_DEF_HZ,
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
    .sdio_media    = NULL, /* SDIO1 装配介质 [待确认]；确认接了卡且划出专用区后填 diag_media_conf_t */
    .emmc_media    = NULL, /* 板载 eMMC 未确认已初始化 + GP 分区 [待确认] */
};

/* 满配板：九项扩展诊断前提全部具备，用于校验能力位推导，并在 G 段真跑一遍数据通路回环 */
static const diag_board_conf_t *full_board(void)
{
    static const diag_periph_conf_t periphs[] = {
        { "uart", 0x00000003u, 1u }, /* 板上只有 UART0/1 */
        { "spi",  0x00000001u, 1u }, /* 只有 SPI0 */
        { "gmac", 0x00000003u, 0u }, /* 业务占用：BOOT 禁写（表内无 CYCLE_READ，RUN 也不排） */
        { "dma",  0x00000001u, 0u }, /* BOOT 禁写，但 version 有 CYCLE_READ：RUN 保留只读比对 */
        /* 环回用到的 PWM0/1 必须允许 BOOT 写：功能项要改 ctrl/full/low/cap_ctrl。
           板级若把该组设成 boot_write=0，环回与裁剪就自相矛盾，这里按具备前提的板子填 */
        { "pwm",  0x00000003u, 1u },
    };
    /* 容差取 20000ppm：主机模型的时基按访问量计费（3us/次），1ms 门控本身就带 ~3000ppm
       量化误差（见 diag_feat_pwm.c 硬件前提 7）。上板后应按实测抖动收严。 */
    static const diag_pwm_loop_conf_t pwm_loop = { .master_ch  = 0u,
                                                   .slave_ch   = 1u,
                                                   .freq_hz    = 1000000u,
                                                   .tol_ppm    = 20000u,
                                                   .src_clk_hz = 100000000u,
                                                   .gate_us    = 1000u };
    /* 诊断扇区取模拟 NOR（64KB）末尾两个 4KB 扇区，真实板卡须避开参数区与固件区 */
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
    /* HPET 容差同理：主机里两次采样之间只隔若干次访问（每次 3us），
       1ms 窗口内的量化抖动远大于板上真实晶振偏差，上板后可收到 50ppm 量级 */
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
    static const diag_board_conf_t    board      = {
        sizeof(diag_board_conf_t), DIAG_BOARD_CONF_VERSION, periphs, 5, &pwm_loop, &spi_nor, &ecc,
        &gmac_comm, uart_comms, 2, i2c_slaves, 1, gpio_pairs, 1, &hpet_cmp, &sdio_media, &emmc_media
    };

    return &board;
}

/* ---- G 段用：一台"接好行为模型"的满配板，跑上电全诊断 ----
   每次重新 seed 硬件（含模型内部状态复位），按板级配置挂模型，可选注入一处故障，
   然后跑完整上电阶段。返回 diag_boot_diag 的首错（0 = 全通过）。
   feat_slices 回传本次建出的功能级时间片数，用于断言"这些项确实排进去跑了"。 */
static int boot_modelled_board(const diag_port_t *port, const diag_board_conf_t *board, uint32_t fault,
                               uint32_t *feat_slices)
{
    diag_config_t          c;
    const diag_item_info_t *tbl;
    uint32_t               n = 0, i, cnt = 0;
    int                    err;

    diag_sim_seed();
    diag_sim_wire_board(board);
    diag_sim_fault_all(0);
    if (fault != 0u)
    {
        diag_sim_fault(fault, 1);
    }

    memset(&c, 0, sizeof(c));
    c.window_us           = 2000u; /* 功能项单片最长 3ms（NOR 擦写），窗口给宽一点避免假性超时 */
    c.ram_bytes_per_slice = 512u;
    c.rom_bytes_per_slice = 4096u;
    c.group_mask          = DIAG_GRP_ALL;
    c.board               = board;

    err = diag_init(port, &c);
    if (err != 0)
    {
        return err;
    }
    tbl = diag_item_table(&n);
    for (i = 0; i < n; i++)
    {
        if (strncmp(tbl[ i ].name, "feat_", 5) == 0)
        {
            cnt++;
        }
    }
    if (feat_slices != NULL)
    {
        *feat_slices = cnt;
    }
    return diag_boot_diag();
}

/* 上电之后按时间片推进运行序列，直到某一片报错或跑满 max_windows 个窗口 */
static int run_until_error(uint32_t max_windows)
{
    uint32_t i;
    int      err;

    for (i = 0; i < max_windows; i++)
    {
        err = diag_run_step();
        if (err != 0)
        {
            return err;
        }
    }
    return 0;
}

/* I 段用：把当前时间片表压成一个指纹（片名 + 类别 + 阶段归属 + 标称耗时），
   用于比对同一块板重复上电时建片是否逐项一致 */
static uint32_t table_fingerprint(void)
{
    const diag_item_info_t *tbl;
    uint32_t                n = 0, i, k, h = 2166136261u;

    tbl = diag_item_table(&n);
    for (i = 0; i < n; i++)
    {
        for (k = 0; tbl[ i ].name[ k ] != '\0'; k++)
        {
            h = (h ^ (uint32_t)(uint8_t)tbl[ i ].name[ k ]) * 16777619u;
        }
        h = (h ^ tbl[ i ].kind) * 16777619u;
        h = (h ^ ((uint32_t)tbl[ i ].in_run << 1) ^ ((uint32_t)tbl[ i ].in_boot << 2) ^
             ((uint32_t)tbl[ i ].boot_only << 3)) * 16777619u;
        h = (h ^ tbl[ i ].est_us) * 16777619u;
    }
    return h;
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
    port.delay_us   = diag_port_delay_us; /* 功能级诊断的前提：移植层必须提供忙等延时 */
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

    /* ---- 0. 未初始化契约：必须赶在首次 diag_init 之前测。
       被拒的 diag_init 不清空已装载状态（这是设计行为，H 段末项专门验证），
       所以"从未 init"这一前提只在进程刚进来时存在。 ---- */
    printf("== 0. 未 init 时的调用契约 ==\n");
    {
        diag_item_stat_t one;
        uint32_t         tn = 9u;
        int              cnt = -1, e1, e2;

        diag_run_status(NULL); /* 传空指针只允许被忽略，不允许崩 */
        CHECK(diag_phase() == DIAG_PHASE_BOOT, "未 init 时 diag_phase() 落在缺省 BOOT");
        CHECK((diag_item_table(&tn) != NULL) && (tn == 0), "未 init 时时间片表长度 0（n=%u）", tn);
        e1 = diag_run_step();
        CHECK(e1 == ERR_DIAG_NOT_INIT, "未 init 就 diag_run_step -> %d (%s)", e1, diag_strerror(e1));
        e2 = diag_boot_diag();
        CHECK(e2 == ERR_DIAG_NOT_INIT, "未 init 就 diag_boot_diag -> %d (%s)", e2, diag_strerror(e2));
        CHECK(diag_item_stats(&one, 1, &cnt) == ERR_DIAG_PARAM, "未 init 就取统计被拒（ERR_DIAG_PARAM）");
        CHECK(diag_item_stat_at(0, &one) == ERR_DIAG_PARAM, "未 init 就取单项统计被拒（ERR_DIAG_PARAM）");
        printf("\n");
    }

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
        uint32_t                 n_before = 0, n_after = 0, i2, present = 0, absent = 0, feat_cnt = 0;
        const diag_item_info_t  *tbl;
        diag_board_conf_t        bad;
        int                      dma_idx = -1, gmac0_idx = -1, uart2_idx = -1, pwm2_idx = -1, pwm0_idx = -1;
        int                      feat_pwm_idx = -1;

        diag_item_table(&n_before);

        /* 挂上行为模型：功能项 ready() 会到芯片层表里解析寄存器名，模型认领过的
           UNCONFIRMED 表项（PWM 输入计数、ECC 计数）此刻才算具备前提 */
        diag_sim_wire_board(board);

        memset(&cfg, 0, sizeof(cfg));
        cfg.window_us           = 600u;
        cfg.ram_bytes_per_slice = 512u;
        cfg.rom_bytes_per_slice = 4096u;
        cfg.group_mask          = DIAG_GRP_ALL;
        cfg.board               = board;
        err                     = diag_init(&port, &cfg);
        CHECK(err == 0, "带板级配置 diag_init 成功");

        /* 寄存器级裁剪：uart 11->2（-9）、spi 4->1（-3）、pwm 6->2（-4）= -16 片；
           功能级时间片是净增项，单独数出来一起核对，避免两个效应混在一个数里 */
        tbl = diag_item_table(&n_after);
        for (i2 = 0; i2 < n_after; i2++)
        {
            if (strncmp(tbl[ i2 ].name, "feat_", 5) == 0)
            {
                feat_cnt++;
            }
        }
        CHECK((n_before + feat_cnt) - n_after == 16, "通道裁剪 16 片 + 功能片 %u 片：时间片 %u -> %u", feat_cnt,
              n_before, n_after);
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
            if (strcmp(tbl[ i2 ].name, "pwm2") == 0)
            {
                pwm2_idx = (int)i2;
            }
            if (strcmp(tbl[ i2 ].name, "pwm0") == 0)
            {
                pwm0_idx = (int)i2;
            }
            if (strcmp(tbl[ i2 ].name, "feat_pwm_loop") == 0)
            {
                feat_pwm_idx = (int)i2;
            }
        }
        CHECK(uart2_idx < 0, "uart2 不在通道掩码内，已剔除");
        CHECK(pwm2_idx < 0, "pwm2 不在通道掩码内，已剔除");
        CHECK((pwm0_idx >= 0) && (tbl[ pwm0_idx ].in_boot == 1), "pwm0 在掩码内且 BOOT 允许写型自检");
        /* 功能级时间片：BOOT-only（in_run=0）且只在上电阶段执行，绝不进运行序列 */
        CHECK((feat_pwm_idx >= 0) && (tbl[ feat_pwm_idx ].in_run == 0) && (tbl[ feat_pwm_idx ].boot_only == 1),
              "feat_pwm_loop 建片且仅上电执行（in_run=%d boot_only=%d）",
              (feat_pwm_idx >= 0) ? (int)tbl[ feat_pwm_idx ].in_run : -1,
              (feat_pwm_idx >= 0) ? (int)tbl[ feat_pwm_idx ].boot_only : -1);
        CHECK((dma_idx >= 0) && (tbl[ dma_idx ].in_boot == 0) && (tbl[ dma_idx ].in_run == 1),
              "dma 业务占用：BOOT 排除(in_boot=%u)，RUN 因 CYCLE_READ 保留(in_run=%u)",
              (dma_idx >= 0) ? tbl[ dma_idx ].in_boot : 0xFF, (dma_idx >= 0) ? tbl[ dma_idx ].in_run : 0xFF);
        CHECK((gmac0_idx >= 0) && (tbl[ gmac0_idx ].in_boot == 0), "gmac0 BOOT 排除");

        CHECK(diag_board_features(&present, &absent) == 0, "能力协商可读");
        CHECK((present == DIAG_FEAT_ALL) && (absent == 0), "满配板：present=0x%03x absent=0x%03x", present, absent);

        /* 缺 PWM 环回与 SD 卡介质的板：对应能力位应为"缺失"而非报错，
           且不能连带把仍存在的板载 eMMC 也判成缺失（两类介质各自独立协商） */
        bad              = *board;
        bad.pwm_loop     = NULL;
        bad.sdio_media   = NULL;
        cfg.board        = &bad;
        err              = diag_init(&port, &cfg);
        CHECK(err == 0, "缺件板 diag_init 成功（缺件不是错误）");
        (void)diag_board_features(&present, &absent);
        CHECK(((absent & (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SDIO_RW)) == (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SDIO_RW))
                  && ((present & (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SDIO_RW)) == 0)
                  && ((present & DIAG_FEAT_EMMC_RW) != 0),
              "缺件能力位标记正确：present=0x%03x absent=0x%03x（emmc 仍在）", present, absent);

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

    /* ---- G. 功能级回环：主机模型真的把数据走了一圈 ----
       逐项证明两件事：
         1) 通路完好时该项判"通过"（不是被跳过）；
         2) 人为把这条通路弄坏时该项判"失败"，并给出对应错误码。
       只有 1 只能说明代码能跑完，只有 2 说明不了它没有恒真。两者都要。 */
    printf("== G. 功能级回环与故障注入（满配板 + 行为模型）==\n");
    {
        const diag_board_conf_t *board = full_board();
        uint32_t                 feat_cnt = 0;
        diag_run_stat_t          gst;
        static const struct
        {
            uint32_t    fault;
            int         expect;
            int         in_run; /* 0=上电阶段检出，1=运行阶段检出 */
            const char *what;
        } cases[] = {
            /* 故障注入 ↔ 进度报告需求编号（验收含义：该需求既能判通过、又能判失败并给出专属码）：
             *   PWM 频偏 → R1.1/R1.2      UART 不返回 / 带回帧错 → R8.2/R8.3     I2C NAK / 数据被改 → R9.2
             *   GPIO 恒 0 → R11.2         GMAC 不回收 / 帧被改 → R6.2            NOR 残留 / 改写 → R4.1/R4.2/R7.2/R7.3
             *   介质位翻转 → R12.2        HPET 停走 → R10.2                     ECC CE / UE 增长 → R5.2 */
            { SIM_FAULT_PWM_DRIFT, ERR_PWM_FUNC, 0, "PWM 时钟环回频偏 10%" },
            { SIM_FAULT_UART_NORX, ERR_UART_LOOPBACK, 0, "UART 环回字节不返回" },
            { SIM_FAULT_UART_FRAME, ERR_UART_LOOPBACK, 0, "UART 环回带回帧错" },
            { SIM_FAULT_I2C_NAK, ERR_I2C_FUNC, 0, "I2C 从设备不应答" },
            { SIM_FAULT_I2C_CORRUPT, ERR_I2C_FUNC, 0, "I2C 回读数据被改写" },
            { SIM_FAULT_GPIO_STUCK, ERR_GPIO_FUNC, 0, "GPIO 输入恒为 0" },
            { SIM_FAULT_GMAC_DROP, ERR_GMAC_LOOPBACK, 0, "GMAC 发送描述符不被回收" },
            { SIM_FAULT_GMAC_CORRUPT, ERR_GMAC_LOOPBACK, 0, "GMAC 回环帧内容被改写" },
            { SIM_FAULT_NOR_STUCK, ERR_SPI_NOR_FUNC, 0, "SPI NOR 擦除后残留 0 位" },
            { SIM_FAULT_NOR_CORRUPT, ERR_SPI_NOR_FUNC, 0, "SPI NOR 回读数据被改写" },
            { SIM_FAULT_MEDIA_CORRUPT, ERR_SDIO_FUNC, 0, "SDIO 介质回读位翻转" },
            { SIM_FAULT_HPET_STOP, ERR_HPET_FUNC, 1, "HPET 主计数器停走" },
            { SIM_FAULT_ECC_CE, ERR_DDR_ECC, 1, "DDR ECC 可纠错错误持续增长" },
            { SIM_FAULT_ECC_UE, ERR_DDR_ECC, 0, "DDR ECC 出现不可纠错错误" },
        };
        uint32_t ci;

        /* G0. 无故障：满配板上电全诊断必须干净通过 */
        err = boot_modelled_board(&port, board, 0u, &feat_cnt);
        diag_run_status(&gst);
        CHECK(err == 0, "满配板 + 行为模型：上电全诊断通过（首错=%d %s）", err, diag_strerror(err));
        CHECK(feat_cnt == 10, "十项功能级时间片全部建出并参与上电诊断（实际 %u 项）", feat_cnt);
        CHECK(diag_feat_pwm_counts() > 0, "PWM 环回实测到边沿计数 %llu（门控窗内确有脉冲过来）",
              (unsigned long long)diag_feat_pwm_counts());
        CHECK(diag_feat_i2c_probed() == 1, "I2C 实际发起事务的从设备数 = %u", diag_feat_i2c_probed());
        CHECK(diag_write_blocked_count() == 0, "功能级诊断没有被写门禁拦下（说明都在 BOOT 内完成）");
        printf("  上电耗时 %llu us，硬件模型写次数 %llu\n", (unsigned long long)gst.boot_span_us,
               (unsigned long long)diag_sim_writes());

        /* 运行序列在无故障时也必须一轮轮跑得完，且不写外设 */
        diag_sim_clear_run_counters();
        err = run_until_error(40u);
        diag_run_status(&gst);
        CHECK(err == 0, "无故障满配板：运行期诊断连续 40 个窗口未误报（误报=%d）", err);
        CHECK(diag_sim_run_writes() == 0, "运行阶段对外设写次数 = %llu（必须为 0）",
              (unsigned long long)diag_sim_run_writes());

        /* G1..n 逐项注入 */
        for (ci = 0; ci < sizeof(cases) / sizeof(cases[ 0 ]); ci++)
        {
            int found;

            found = boot_modelled_board(&port, board, cases[ ci ].fault, NULL);
            if (cases[ ci ].in_run && (found == 0))
            {
                found = run_until_error(60u);
            }
            CHECK(found == cases[ ci ].expect, "%-24s -> %d (%s)", cases[ ci ].what, found, diag_strerror(found));
            diag_sim_fault_all(0);
        }
        printf("\n");
    }

    /* ---- H. 接口误用与参数边界（负向用例）----
       每条只破坏一处配置：diag_init 必须明确拒绝（返回 ERR_DIAG_PARAM），而不是带着坏配置继续跑。
       拒绝之后上一次成功装载的配置必须原样还在：移植方最难发现的错误是"改了没生效"。 */
    printf("== H. 接口误用与参数边界 ==\n");
    {
        diag_port_t                p;
        diag_config_t              c;
        diag_board_conf_t          bd;
        ramDiag_t                  rd;
        const diag_board_conf_t   *cur;
        const diag_item_info_t    *tbl;
        static uint8_t             small_ws[ 512 ];
        uint32_t                   n_ref = 0, n_now = 0, n_zero = 0, est;
        int                        e, k;

        /* H1 端口必填项与工作区对齐 */
        e = diag_init(NULL, &cfg);
        CHECK(e == ERR_DIAG_PARAM, "端口指针为 NULL -> %d (%s)", e, diag_strerror(e));

        p = port;
        p.now_us = NULL;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "端口缺 now_us 时基被拒");
        p = port;
        p.crit_enter = NULL;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "端口缺 crit_enter 被拒");
        p = port;
        p.crit_exit = NULL;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "端口缺 crit_exit 被拒");
        p = port;
        p.ram_base = 0;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "RAM 工作区基址为 0 被拒");
        p = port;
        p.ram_len = (uint32_t)sizeof(small_ws);
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "RAM 工作区小于分片上限 %u 字节被拒", RAM_DIAG_MAX_SLICE);
        p = port;
        p.rom_base = 0;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "常量区基址为 0 被拒");
        p = port;
        p.ram_len = RAM_WS_BYTES - 3u;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "RAM 工作区长度非 8 倍数被拒");
        p = port;
        p.rom_len = ROM_WS_BYTES - 5u;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "常量区长度非 8 倍数被拒");

        c = cfg;
        c.ram_bytes_per_slice = 516u;
        CHECK(diag_init(&port, &c) == ERR_DIAG_PARAM, "RAM 分片大小非 8 倍数被拒");
        c = cfg;
        c.rom_bytes_per_slice = 4092u;
        CHECK(diag_init(&port, &c) == ERR_DIAG_PARAM, "常量区分片大小非 8 倍数被拒");

        /* 板级结构头两个字段：版本不符 E 段已测，这里测 size 偏小（调用方用的是旧头文件） */
        bd    = *full_board();
        c     = cfg;
        bd.size   = sizeof(diag_board_conf_t) - 8u;
        c.board   = &bd;
        CHECK(diag_init(&port, &c) == ERR_DIAG_PARAM, "板级结构 size 偏小被拒");
        bd    = *full_board();
        c     = cfg;
        bd.version = 0u;
        c.board    = &bd;
        CHECK(diag_init(&port, &c) == ERR_DIAG_PARAM, "板级结构 version 为 0 被拒");

        /* H2 缺省回填：这些不是错误，必须成功，并按库内缺省生效（可观测点：标称耗时） */
        CHECK(diag_init(&port, NULL) == 0, "cfg 传 NULL 时按缺省装载");
        tbl = diag_item_table(&n_now);
        est = 0;
        for (k = 0; (uint32_t)k < n_now; k++)
        {
            if (strcmp(tbl[ k ].name, "ram") == 0)
            {
                est = tbl[ k ].est_us;
            }
        }
        CHECK(est == 40u, "缺省 RAM 分片 512B -> 标称 40us/片（实测 %u）", est);

        c = cfg;
        c.board = NULL;
        c.ram_bytes_per_slice = RAM_DIAG_MAX_SLICE + 64u;
        CHECK(diag_init(&port, &c) == 0, "RAM 分片超 GALPAT 缓冲上限：回落缺省而非报错");
        tbl = diag_item_table(&n_now);
        est = 0;
        for (k = 0; (uint32_t)k < n_now; k++)
        {
            if (strcmp(tbl[ k ].name, "ram") == 0)
            {
                est = tbl[ k ].est_us;
            }
        }
        CHECK(est == 40u, "超上限分片实际按缺省 512B 生效（标称 %u us）", est);

        c = cfg;
        c.board     = NULL;
        c.window_us = 0u;
        CHECK(diag_init(&port, &c) == 0, "window_us=0 回落缺省 1000us 而非报错");

        c = cfg;
        c.board      = NULL;
        c.group_mask = 0u;
        CHECK(diag_init(&port, &c) == 0, "group_mask=0 被当作全组而非什么都不诊断");
        (void)diag_item_table(&n_zero);
        c = cfg;
        c.board      = NULL;
        c.group_mask = DIAG_GRP_ALL;
        CHECK(diag_init(&port, &c) == 0, "显式 DIAG_GRP_ALL 装载");
        (void)diag_item_table(&n_now);
        CHECK(n_zero == n_now, "group_mask=0 与 DIAG_GRP_ALL 建片数一致（%u vs %u）", n_zero, n_now);

        /* H3 工作区参数自检是公开接口：业务在建表前可自查，逐条给出不合法形状 */
        memset(&rd, 0, sizeof(rd));
        rd.mdb.addr     = (uint64_t)(uintptr_t)g_ram_ws;
        rd.mdb.len      = RAM_WS_BYTES;
        rd.mdb.mode     = ST_CYCLE_MODE;
        rd.mdb.diagSize = 512u;
        rd.mdb.remainSize = RAM_WS_BYTES;
        rd.method       = GALPAT_MODE;
        CHECK(diag_ram_param_check(&rd) == 0, "合法的 RAM 工作区参数通过自检");
        CHECK(diag_ram_param_check(NULL) == ERR_RAM_PARA, "空指针被 RAM 参数自检拒");
        rd.mdb.diagSize = RAM_DIAG_MAX_SLICE + 8u;
        CHECK(diag_ram_param_check(&rd) == ERR_RAM_PARA, "分片超过备份缓冲上限被拒");
        rd.mdb.diagSize = 512u;
        rd.mdb.remainSize = RAM_WS_BYTES + 8u;
        CHECK(diag_ram_param_check(&rd) == ERR_RAM_PARA, "剩余长度大于总长被拒");
        rd.mdb.remainSize = RAM_WS_BYTES;
        rd.method         = (uint32_t)MARCH13N_MODE + 1u;
        CHECK(diag_ram_param_check(&rd) == ERR_RAM_PARA, "未知扫描算法被拒");
        rd.method     = GALPAT_MODE;
        rd.mdb.mode   = 9u;
        CHECK(diag_ram_param_check(&rd) == ERR_RAM_PARA, "未知推进模式被拒");
        rd.mdb.mode   = ST_CYCLE_MODE;
        rd.mdb.diagSize = 0u;
        CHECK(diag_ram_param_check(&rd) == ERR_RAM_PARA, "分片为 0 被拒");
        rd.mdb.diagSize = 512u;
        rd.mdb.len      = RAM_WS_BYTES - 3u;
        CHECK(diag_ram_param_check(&rd) == ERR_RAM_PARA, "工作区总长非 8 倍数被拒");
        CHECK(diag_rom_param_check(NULL) == ERR_CONST_RAM_PARA, "空指针被常量区参数自检拒");

        /* H4 通道越界：只列"基址随通道号变化"的多通道外设——这类组越界通道会算到别的
           PCI 功能/别的控制器上，必须报错。dma/cross_switch/intctrl/pcie/hpet/sdio/emmc/
           gpio/crypto/ddr_ecc 是单实例组，base() 本身忽略 ch，越界调用等价于把同一块再诊断
           一遍（结果无害但不报错），不在此列。spi 用外设专属码 ERR_SPI_PARAMETER 而非
           ERR_DIAG_RANGE，属码表一致性待收敛项（见 docs/代码清单.xlsx「问题与改动」）。 */
        {
            static const struct
            {
                const char *name;
                int       (*fn)(uint64_t, diag_phase_t);
                uint32_t   chans;
                int        code;
            } devs[] = {
                { "uart", diag_uart_reg, 11u, ERR_DIAG_RANGE      },
                { "spi",  diag_spi_reg,  4u,  ERR_SPI_PARAMETER   },
                { "i2c",  diag_i2c_reg,  4u,  ERR_DIAG_RANGE      },
                { "can",  diag_can_reg,  6u,  ERR_DIAG_RANGE      },
                { "pwm",  diag_pwm_reg,  6u,  ERR_DIAG_RANGE      },
                { "gmac", diag_gmac_reg, 2u,  ERR_DIAG_RANGE      },
            };
            uint64_t blocked = diag_write_blocked_count();

            for (k = 0; k < (int)(sizeof(devs) / sizeof(devs[ 0 ])); k++)
            {
                e = devs[ k ].fn(devs[ k ].chans, DIAG_PHASE_RUN);
                CHECK(e == devs[ k ].code, "%-5s 越界通道 %u -> %d (%s)", devs[ k ].name, devs[ k ].chans, e,
                      diag_strerror(e));
                e = devs[ k ].fn(0u, DIAG_PHASE_RUN);
                CHECK(e != ERR_DIAG_RANGE, "%-5s 合法通道 0 不报越界（实际 %d %s）", devs[ k ].name, e,
                      diag_strerror(e));
            }
            CHECK(diag_write_blocked_count() == blocked, "运行阶段直接调用寄存器级入口也没有写外设（拦截增量 %llu）",
                  (unsigned long long)(diag_write_blocked_count() - blocked));
        }

        /* H5 坏配置被拒之后，装载状态必须停在上一次成功值（时间片表 + 板级绑定） */
        CHECK(diag_init(&port, &cfg) == 0, "重新装载 MCC201 配置作为对照基线");
        cur   = diag_board();
        (void)diag_item_table(&n_ref);
        p = port;
        p.now_us = NULL;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "坏端口配置被拒");
        (void)diag_item_table(&n_now);
        CHECK(n_now == n_ref, "被拒之后时间片表长度不变（%u -> %u）", n_ref, n_now);
        CHECK(diag_board() == cur, "被拒之后板级绑定仍指向上一次成功的配置");
        CHECK(diag_run_step() == 0, "被拒之后原有配置仍可正常调度");
        printf("\n");
    }

    /* ---- I. 运行序列完整性与幂等（交付-1 的调度契约）----
       H 段证明"坏配置进不来"，I 段证明"好配置跑得住"：
       一整轮的每个时间片都被执行到、重复上电建片逐项一致、时间窗不满足时既不卡死也不隐瞒。 */
    printf("== I. 运行序列完整性与幂等 ==\n");
    {
        const diag_board_conf_t *board = full_board();
        const diag_item_info_t  *tbl;
        diag_item_stat_t         stat;
        diag_run_stat_t          ist;
        diag_config_t            sc;
        uint32_t                 n = 0, i2, run_items = 0, covered = 0, est_sum = 0, steps = 0;
        uint32_t                 fp1 = 0, fp2 = 0, n2 = 0;
        uint16_t                 pos_before;
        int                      advanced = 0;
        uint32_t                 win;

        err = boot_modelled_board(&port, board, 0u, NULL);
        CHECK(err == 0, "I 前置：满配板上电通过（首错 %d %s）", err, diag_strerror(err));

        /* I1 一整轮全覆盖 */
        tbl = diag_item_table(&n);
        for (i2 = 0; i2 < n; i2++)
        {
            if (tbl[ i2 ].in_run)
            {
                run_items++;
                est_sum += tbl[ i2 ].est_us;
            }
        }
        fp1 = table_fingerprint();
        diag_run_status(&ist);
        CHECK(ist.est_total_us == est_sum, "本轮标称耗时 = 各运行片 est_us 合计（%u vs %u us）", ist.est_total_us,
              est_sum);

        diag_sim_clear_run_counters();
        do
        {
            err = diag_run_step();
            steps++;
            diag_run_status(&ist);
        } while ((err == 0) && (ist.round_done == 0) && (steps < 400u));

        CHECK(err == 0, "跑满一整轮没有误报（用了 %u 个窗口，错误 %d %s）", steps, err, diag_strerror(err));
        CHECK(ist.slice_total == run_items, "运行序列长度 = 表内 in_run 项数（%u vs %u）", ist.slice_total, run_items);
        CHECK(ist.round_done == 1, "第 %u 个调度窗口收尾一整轮（slice_total=%u）", steps, ist.slice_total);
        CHECK(ist.slice_pos == 0, "一轮结束后游标复位（slice_pos=%u / total=%u）", ist.slice_pos, ist.slice_total);
        CHECK(ist.rounds >= 1u, "完成轮数计数 = %u", ist.rounds);

        for (i2 = 0; i2 < n; i2++)
        {
            if (!tbl[ i2 ].in_run)
            {
                continue;
            }
            if ((diag_item_stat_at(i2, &stat) == 0) && (stat.runs >= 1u) && (stat.errors == 0u))
            {
                covered++;
            }
        }
        CHECK(covered == run_items, "一整轮覆盖全部运行期时间片（%u/%u）", covered, run_items);
        CHECK(ist.overrun == 0, "整轮推进没有一次超出时间窗（overrun=%llu）", (unsigned long long)ist.overrun);
        CHECK(ist.max_span_us <= 2000u, "最大单窗口 %llu us 不超过配置窗口 2000 us",
              (unsigned long long)ist.max_span_us);
        CHECK(diag_sim_run_writes() == 0, "整轮运行期对外设写次数 = %llu（必须为 0）",
              (unsigned long long)diag_sim_run_writes());

        /* I2 重复上电幂等：带滚动基准的功能项（ECC 计数 / HPET 比对 / PWM 环回）
           必须在上电时复位基准，否则第二次上电会拿上一轮的采样做差而误报 */
        err = boot_modelled_board(&port, board, 0u, NULL);
        CHECK(err == 0, "同一块板第二次上电仍然通过（滚动基准已复位，首错 %d %s）", err, diag_strerror(err));
        fp2 = table_fingerprint();
        (void)diag_item_table(&n2);
        CHECK(n2 == n, "第二次上电时间片数不变（%u -> %u）", n, n2);
        CHECK(fp1 == fp2, "第二次上电的片名/类别/阶段归属/标称耗时逐项一致（指纹 0x%08x）", fp2);

        /* I3 时间窗预算的下界行为：窗口比多数单片标称耗时还小时，
           调度必须"每窗至少推进一片"（不能原地空转），并且把超窗如实记下来 */
        memset(&sc, 0, sizeof(sc));
        sc.window_us           = 60u;
        sc.ram_bytes_per_slice = 512u;
        sc.rom_bytes_per_slice = 4096u;
        sc.group_mask          = DIAG_GRP_ALL;
        sc.board               = board;
        err                    = diag_init(&port, &sc);
        CHECK(err == 0, "极小时间窗仍可装载：预算是运行期观测项，不是参数错误");
        diag_run_status(&ist);
        for (win = 0; win < 20u; win++)
        {
            pos_before = ist.slice_pos;
            err        = diag_run_step();
            diag_run_status(&ist);
            if ((ist.slice_pos != pos_before) || (ist.round_done != 0))
            {
                advanced++;
            }
            if (err != 0)
            {
                break;
            }
        }
        CHECK(err == 0, "极小时间窗下连续 20 个窗口未误报（第 %u 个窗口错误 %d %s）", win, err, diag_strerror(err));
        CHECK(advanced == 20, "每个窗口都至少推进一个时间片（推进 %d/20）", advanced);
        CHECK(ist.overrun > 0, "窗口不够用时超窗被如实记账（overrun=%llu）", (unsigned long long)ist.overrun);
        printf("\n");
    }

    /* ---- J. 错误码表自洽：每个码都要有可读描述，否则现场只看到裸数字（对应「错误码清单」表）---- */
    printf("== J. 错误码描述覆盖 ==\n");
    {
        int code, missing = 0;

        CHECK(strcmp(diag_strerror(0), "no error") == 0, "0 号描述为 no error（实际 %s）", diag_strerror(0));
        for (code = 1; code < ERR_END; code++)
        {
            if (strcmp(diag_strerror(code), "unknown diagnostic error") == 0)
            {
                printf("  缺描述的错误码：%d\n", code);
                missing++;
            }
        }
        CHECK(missing == 0, "全部 %d 个错误码都有可读描述（缺 %d 个）", (int)ERR_END - 1, missing);
        CHECK(strcmp(diag_strerror(ERR_END), "unknown diagnostic error") == 0, "上溢码回落 unknown，不越界读表");
        CHECK(strcmp(diag_strerror(-1), "unknown diagnostic error") == 0, "负数码回落 unknown，不越界读表");
        printf("\n");
    }

    printf("\n结果：%s（失败项 %d）\n", (g_fail == 0) ? "全部通过" : "存在失败", g_fail);
    return (g_fail == 0) ? 0 : 1;
}
