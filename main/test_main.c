/**************************************************************************************************
 * Filename:   test_main.c
 * Purpose:    diaglib-1500k 主机模拟回归测试用例（原 main.c 的全部断言与故障注入用例）。
 *             应用示例已拆分到 main_host.c（主机模拟应用）与 main_board.c（板端应用），
 *             本文件只负责在无板卡环境下证明库的行为与硬约束：
 *             1) 用 port/host/diag_sim.c 的模型地址代替板端 port、用板级参考表驱动时间片；
 *             2) 断言上电全诊断、运行期只读分片、写保护、工作区恢复、故障注入、
 *                板级能力协商、接口误用拒绝、调度完整性与错误码覆盖。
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
 *               8) 一整轮的每个运行期时间片都必须真的被执行到，重复上电结果一致（I 段）；
 *               9) 每个错误码都要有可读描述，越界码不得越界读表（J 段）。
 *
 * 测试分段导览（按 main() 中的打印顺序）：
 *   0 段：尚未 diag_init 时调用各接口，确认返回 ERR_DIAG_NOT_INIT/ERR_DIAG_PARAM 而不是崩溃；
 *   A 段：上电全诊断（R2.1~R2.3 寄存器、R3.1 指令 C 等价、R5.1 内存/常量区），确认会写外设并恢复；
 *   B 段：运行期按时间片推进，确认只读、时间窗不超、临界区配对、工作区内容恢复；
 *   C 段：运行期直接调用写接口，确认被写保护拦下且硬件模型看不到写入；
 *   D 段：篡改常量区一个位，确认运行期 CRC 监测能报 ERR_CONST_RAM；
 *   E 段：板级裁剪、能力位推导、结构版本检查；
 *   F 段：MCC201 实际板级配置下的时间片与能力协商结果；
 *   G 段：十项功能级诊断的“健康通过 + 故障注入失败”双向证明；
 *   H 段：非法端口/配置/参数被拒，且拒绝后不破坏上一次成功装载的状态；
 *   I 段：一整轮运行序列覆盖完整、重复上电建片一致、极小时间窗下的下界行为；
 *   J 段：错误码表覆盖齐全，越界码回退到 unknown，不越界读表。
 *
 * 阅读提示：
 *   - 每个 CHECK 通过会打印 [ ok ]，失败打印 [ FAIL ] 并累加 g_fail，最后以进程退出码表示结果；
 *   - 所有测试只操作主机模拟设备，不会访问真实硬件；测试内存是文件内的静态数组；
 *   - 修改诊断逻辑或板级配置后，先跑本文件确认没有破坏上述硬约束，再上板验证。
 *
 * build:      make -f Makefile.host test  /  ./build-host/diag_test
 *             回归另两轮：make -f Makefile.host san（ASan+UBSan）、make -f Makefile.host strict（窄化告警）
 *             或 cmake -S . -B build-host -DDIAG_HOST_SIM=ON && cmake --build build-host
 * 合同需求:   需求验收演示：A/B/C/D/F 段覆盖 R2.1~R2.3、R3.1、R5.1；G 段覆盖 R1.2/R4.1/R4.2/R5.2/R6.2/R7.2/R7.3/R8.2/R8.3/R9.2/R10.2/R11.2/R12.2 的数据回环与故障注入；H 段验证交付-2 的移植接口使用规则（非法配置一律被拒），I 段验证交付-1 的调度规则（一轮全覆盖 + 时间窗预算）；J 段验证对外错误码表自洽
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "diaglib/diag_api.h"
#include "diaglib/diag_config.h"
#include "diaglib/diag_io.h" /* 写保护自检需要直接用 writeb */
#include "diaglib/peripheral_reg.h"
#include "diaglib/ram_diag.h" /* 工作区参数自检是公开接口，负向用例需要直接调用 */
#include "diaglib/errno_diag.h"
#include "../port/host/diag_sim.h"
#include "../src/feat/diag_feat.h" /* 功能级诊断的自观测接口（计数、探测数） */

/* 测试文件只依赖公开头文件和主机模拟接口；不直接包含板端私有实现，保证测试视角
   与移植方一致，避免测试因为拿到内部符号而掩盖公开接口缺失的问题。 */

/*
 * 诊断工作区：真实板端由链接脚本划出独占段，主机测试用两个静态数组代替。
 * 之所以用静态数组而不是栈上数组，是因为诊断工作区要在整个进程生命周期内保持
 * 固定地址、固定长度，且不能被测试函数调用栈覆盖；ram_len/rom_len 也必须按 8 字节
 * 对齐，因为内存测试按 64 位单元读写。
 */
/* ---- 诊断工作区：模拟环境用静态数组代替链接脚本里的独占段 ---- */

#define RAM_WS_BYTES (16u * 1024u) /* 上电全扫 + 运行期分片轮转 */
#define ROM_WS_BYTES (8u * 1024u)  /* 常量区 CRC 监测对象 */

static uint8_t g_ram_ws[ RAM_WS_BYTES ];
static uint8_t g_rom_ws[ ROM_WS_BYTES ];

/*
 * 全局失败计数：每个失败的 CHECK 加一，main 结尾根据它决定返回码。
 * 该变量只在单线程测试进程中使用，因此不需要加锁或原子操作。
 */
static int g_fail;

/*
 * CHECK 断言宏：条件成立打印 [ ok ]，不成立打印 [ FAIL ] 并累加失败数。
 * 每个断言都带中文说明和实际值，便于看到失败时不用再翻代码猜是哪一步。
 * 注意：宏不会立刻退出，因此即使前面失败，后面的检查仍会继续执行并打印更多信息。
 */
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

/*
 * 工作区内容校验和：不是标准 CRC 算法，只是一个简单的滚动哈希，
 * 用于在诊断前后各算一次，确认“备份-改写-恢复”后内存内容逐字节相同。
 * 选它是因为计算简单、不依赖库函数，且对单字节变化很敏感，足够测试恢复正确性。
 */
static uint32_t checksum(const uint8_t *p, uint32_t len)
{
    uint32_t i, sum = 0;
    for (i = 0; i < len; i++)
    {
        sum = sum * 131u + p[ i ];
    }
    return sum;
}

/* 给常量区填入可重复的字节图案，便于 CRC 监测发现任意一位变化。 */
static void fill_rom_pattern(void)
{
    uint32_t i;
    for (i = 0; i < ROM_WS_BYTES; i++)
    {
        g_rom_ws[ i ] = (uint8_t)(i * 7u + 3u);
    }
}

/* 给 RAM 工作区填入另一种图案，避免与常量区内容相同造成测试相互掩盖。 */
static void fill_ram_pattern(void)
{
    uint32_t i;
    for (i = 0; i < RAM_WS_BYTES; i++)
    {
        g_ram_ws[ i ] = (uint8_t)(i ^ (i >> 3));
    }
}

/*
 * 打印时间片规划：显示总数、参与运行期的数量、仅上电执行的数量和预计总耗时，
 * 并抽取前几项与末尾几项展示名称/分组/阶段归属。它只用于人读日志，不参与断言。
 */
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
    printf("  参与运行期分片 = %u，仅上电执行 = %u，预计单轮总耗时 = %u us\n", run_cnt, boot_only_cnt, est_sum);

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

/* 打印前 12 个诊断项的累计执行次数、错误次数、最近错误码和单次最长耗时。 */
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
       芯片层 spi 表有 CYCLE_READ（SPCR/SPER/SFC 三项/TIMER0~2），故 RUN 保留只读基准比对 */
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
    /* 手册 §17.4.2 测量模式按“周期锁存”判定：期望值 = src_clk_hz/freq_hz = 100000 个时钟，
       ±1 时钟量化即 10ppm；门控 2ms 覆盖 2 个输入周期（锁存有效性的下限）。
       容差取 20000ppm 留足调度抖动余量，上板后按实测收严。 */
    static const diag_pwm_loop_conf_t pwm_loop = { .master_ch  = 0u,
                                                   .slave_ch   = 1u,
                                                   .freq_hz    = 1000u,
                                                   .tol_ppm    = 20000u,
                                                   .src_clk_hz = 100000000u,
                                                   .gate_us    = 2000u };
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
   feat_slices 回传本次建出的功能级时间片数，用于断言"这些项确实排进去跑了"。
   为什么每次都要重新 seed：功能诊断有滚动基准（如 ECC 计数、HPET 时间差），
   如果沿用上一次的状态，第二次上电会把正常值算成巨大偏差，导致测试结果不可重复。
   为什么窗口给 2000us：NOR 擦写等模拟操作按延时计费，单片最长约 3ms，
   窗口太窄会在无故障时也触发超窗计数，这种超窗不是库缺陷而是测试配置不合适。 */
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

/*
 * 上电之后按时间片推进运行序列，直到某一片报错或跑满 max_windows 个窗口。
 * 返回最后一次 diag_run_step 的错误码：0 表示窗口用完仍未报错；
 * 非 0 表示某个时间片在运行期发现了故障。G 段的运行期故障注入用例用它等待错误出现。
 */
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

/*
 * I 段用：把当前时间片表压成一个指纹（片名 + 类别 + 阶段归属 + 预计耗时），
 * 用于比对同一块板重复上电时建片是否逐项一致。
 * 这里使用 FNV-1a 风格的简单哈希：逐字节混合名称，再依次混入类别、阶段标志和预计耗时。
 * 指纹相同不代表绝对没有碰撞，但足以在测试中发现“重复上电后多片/少片/错序”。
 */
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

/*
 * 测试主流程：按 0/A/B/C/D/E/F/G/H/I/J 的顺序执行。
 * 为什么把“未初始化调用规则”（0 段）放在最前面：一旦 diag_init 成功，库里就保留了
 * 上一份配置；后续负向用例会验证被拒初始化不破坏旧配置，因此“从未初始化”这个状态
 * 只有进程刚启动时存在，必须最先检查。
 */
int main(void)
{
    diag_port_t     port;
    diag_config_t   cfg;
    diag_run_stat_t st;
    int             err, i, rounds_seen = 0, windows = 0;
    uint32_t        ram_sum_before, ram_sum_after;

    /* 打印库版本，便于对照验收记录确认当前运行的是哪一版诊断库。 */
    printf("%s\n\n", diag_version());

    /* ---- 0. 装载端口 ----
       端口四要素：
         - now_us / crit_enter / crit_exit：调度计时和临界区保护，三项必填；
         - delay_us：功能级诊断的等待前提，本测试提供，缺省时相关功能项禁用；
         - ram_base/len、rom_base/len：诊断独占工作区，必须 8 字节对齐且不与其他数据重叠。
       diag_sim_seed 把所有模拟寄存器和行为模型恢复到初始状态，保证各段测试互不影响。 */
    diag_sim_seed();

    /*
     * 构造主机模拟端口：每个回调都指向 port/host/diag_sim.c 的模拟实现。
     *   - now_us：返回虚拟微秒时钟，每次寄存器访问加 3us，因此耗时测试可重复；
     *   - crit_enter/crit_exit：只维护嵌套深度，测试结束后必须回到 0；
     *   - log：默认静默，只有打开详细日志时才打印；
     *   - delay_us：推进虚拟时钟，不真正睡眠，供功能级诊断等待使用；
     *   - ram/rom：指向本文件顶部的两个静态数组。
     * 这些字段一旦缺失就会被 H 段判为非法端口，因此这里全部填写完整。
     */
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

    /*
     * 运行层配置：
     *   - window_us=600：模拟主控周期中留给诊断的空闲时间上限；
     *   - ram/rom_bytes_per_slice：每个时间片处理的内存大小，取小值让测试多切几片；
     *   - group_mask=DIAG_GRP_ALL：全部诊断组参与；
     *   - stop_on_error=0：上电阶段哪怕出错也继续跑完，便于一次看到全部问题。
     */
    memset(&cfg, 0, sizeof(cfg));
    cfg.window_us           = 600u; /* 模拟主控周期空闲余量 */
    cfg.ram_bytes_per_slice = 512u;
    cfg.rom_bytes_per_slice = 4096u;
    cfg.group_mask          = DIAG_GRP_ALL;
    cfg.stop_on_error       = 0u;

    /* 给工作区填初始图案，后续恢复检查以这些内容为对照。 */
    fill_ram_pattern();
    fill_rom_pattern();

    /* ---- 0. 未初始化时的调用规则：必须赶在首次 diag_init 之前测。
       被拒的 diag_init 不清空已装载状态（这是设计行为，H 段末项专门验证），
       所以"从未 init"这一前提只在进程刚进来时存在。
       本段验证：
         1) 状态查询接口在未初始化时返回安全缺省值或忽略空指针；
         2) 启动上电/运行诊断前必须先装载，否则明确返回 ERR_DIAG_NOT_INIT；
         3) 统计接口不能凭空返回数据，必须返回 ERR_DIAG_PARAM。 ---- */
    printf("== 0. 未 init 时的调用规则 ==\n");
    {
        diag_item_stat_t one;
        uint32_t         tn = 9u;
        int              cnt = -1, e1, e2;

        /* 空指针参数只允许被忽略，不允许崩溃：先确认它不会解引用空地址。 */
        diag_run_status(NULL); /* 传空指针只允许被忽略，不允许崩 */
        /* 未装载时阶段查询返回缺省 BOOT；这是安全缺省，不表示已经完成上电诊断。 */
        CHECK(diag_phase() == DIAG_PHASE_BOOT, "未 init 时 diag_phase() 落在缺省 BOOT");
        /* 时间片表指针不能为空（避免调用方解引用空指针），长度必须为 0。 */
        CHECK((diag_item_table(&tn) != NULL) && (tn == 0), "未 init 时时间片表长度 0（n=%u）", tn);
        /* 未装载时运行阶段接口必须给出“未初始化”专用错误码，而不是按空表返回成功。 */
        e1 = diag_run_step();
        CHECK(e1 == ERR_DIAG_NOT_INIT, "未 init 就 diag_run_step -> %d (%s)", e1, diag_strerror(e1));
        /* 上电诊断同样要求先 diag_init，防止误把未初始化状态当成“全部通过”。 */
        e2 = diag_boot_diag();
        CHECK(e2 == ERR_DIAG_NOT_INIT, "未 init 就 diag_boot_diag -> %d (%s)", e2, diag_strerror(e2));
        /* 统计接口要求先装载；未装载时没有时间片可统计，返回参数错误而不是伪造数据。 */
        CHECK(diag_item_stats(&one, 1, &cnt) == ERR_DIAG_PARAM, "未 init 就取统计被拒（ERR_DIAG_PARAM）");
        CHECK(diag_item_stat_at(0, &one) == ERR_DIAG_PARAM, "未 init 就取单项统计被拒（ERR_DIAG_PARAM）");
        printf("\n");
    }

    /*
     * 正式装载：diag_init 会校验端口/配置、绑定板级配置、按通道展开时间片表。
     * 从这里开始库进入可用状态；后续 E/F/G 段会多次重新装载不同板级配置。
     */
    err = diag_init(&port, &cfg);
    printf("diag_init -> %d (%s)\n\n", err, diag_strerror(err));
    if (err != 0)
    {
        return 1;
    }
    print_plan("== 时间片规划（无板级裁剪，diag_init 之后确定）==");

    /* ---- A. 上电初始化阶段：全诊断 ----
       R2.1~R2.3 寄存器诊断需要“写模板-回读-恢复”，R3.1 指令诊断需要真实执行指令，
       这些动作只在 BOOT 阶段允许。本段验证：
         1) 全诊断返回 0；
         2) 上电阶段确实发生过外设写（说明不是只读空跑）；
         3) 上电结束后阶段自动切到 RUN，为后续只读运行做准备。 */
    printf("== A. 上电全诊断 ==\n");
    /* 上电诊断会真实写寄存器模板并在结束时恢复，因此必须在业务启动前调用。 */
    err = diag_boot_diag();
    diag_run_status(&st);
    printf("  diag_boot_diag -> %d (%s)\n", err, diag_strerror(err));
    printf("  耗时 %llu us，外设写次数 %llu\n", (unsigned long long)st.boot_span_us,
           (unsigned long long)diag_sim_writes());
    /* 上电全诊断正常应返回 0；返回非 0 时 diag_strerror 可给出具体类别。 */
    CHECK(err == 0, "上电全诊断全部项通过");
    /* 写次数大于 0：证明上电阶段确实执行了寄存器写模板回读和内存改写恢复，不是空跑。 */
    CHECK(diag_sim_writes() > 0, "上电阶段确实执行了读写型诊断（写 %llu 次）", (unsigned long long)diag_sim_writes());
    /* 上电结束后库自动进入 RUN 阶段；之后所有寄存器写入口都会被写保护拦截。 */
    CHECK(diag_phase() == DIAG_PHASE_RUN, "上电完成后自动进入运行阶段");
    printf("\n");

    /* 记录上电诊断后 RAM 工作区的校验和，作为 B 段运行期分片恢复检查的对照。 */
    ram_sum_before = checksum(g_ram_ws, RAM_WS_BYTES);

    /* ---- B. 运行阶段：按时间片推进 ----
       这里模拟主控周期性调用 diag_run_step()，每次只给窗口预算内的时间片。
       本段验证运行期硬约束：
         - 连续调度能完成至少一整轮；
         - 运行期对外设写次数必须为 0；
         - 运行期读次数大于 0，证明确实在读取比对；
         - 单窗口不超过 window_us，超窗计数保持 0；
         - 没有写操作被写保护拦下（说明寄存器表配置本身没有越界写）；
         - 临界区进入/退出成对，不残留关中断状态；
         - RAM 分片临时改写后又恢复，整个工作区校验和不变。 */
    printf("== B. 运行期时间片分步诊断 ==\n");
    /* 清零运行期读写计数，从下一次调用开始只统计 RUN 阶段的访问。 */
    diag_sim_clear_run_counters();

    /* 最多推进 400 个调度窗口：正常情况下几十个窗口就能完成一轮；
       上限用于防止调度逻辑出错时测试陷入死循环。 */
    for (i = 0; i < 400; i++)
    {
        err = diag_run_step();
        windows++;
        /* 每次调度后读取状态：本轮是否完成、当前错误码、最近耗时和累计超窗数。 */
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

    /* 以下打印用于观察调度节奏：窗口数、完成轮数、单片最长耗时和超窗次数。 */
    printf("  调度窗口 %d 次 -> 完成轮数 %d（平均每个窗口推进 %.2f 个时间片）\n", windows, rounds_seen,
           (double)rounds_seen * (double)st.slice_total / (double)windows);
    /* 打印运行窗口统计：分片数、最长窗口、超窗次数，便于人工复核时间预算。 */
    printf("  运行序列 %u 片/轮；最大单窗口 %llu us（时间窗 %u us）；超时间窗次数 %llu\n", st.slice_total,
           (unsigned long long)st.max_span_us, cfg.window_us, (unsigned long long)st.overrun);
    printf("  一整轮预计耗时 %u us，被切成 %u 片，每轮需跨 %d 个调度窗口\n", st.est_total_us, st.slice_total,
           (int)(st.est_total_us / cfg.window_us) + 1);

    /* 以下断言逐条对应运行期硬约束，任何一条失败都说明库行为越界。 */
    CHECK(rounds_seen > 0, "至少完整跑完一轮运行期诊断（%d 轮）", rounds_seen);
    /* 硬件模型独立计数，不依赖库自己的“我以为没写”判断，因此这条最能证明只读。 */
    CHECK(diag_sim_run_writes() == 0, "运行阶段对外设写次数 = %llu（必须为 0）",
          (unsigned long long)diag_sim_run_writes());
    /* 读次数大于 0：避免“什么都不做所以没写也零超窗”的假通过。 */
    CHECK(diag_sim_run_reads() > 0, "运行阶段确有只读比对发生（读 %llu 次）",
          (unsigned long long)diag_sim_run_reads());
    /* 时间窗由 port.now_us 测量，测试环境每次访问固定耗时 3us，数值可重复。 */
    CHECK(st.overrun == 0, "没有一次调度超出 window_us 时间窗（overrun=%llu）", (unsigned long long)st.overrun);
    /* 写保护计数为 0：运行期没有诊断项尝试写寄存器，表里的只读标记正确。 */
    CHECK(diag_write_blocked_count() == 0, "没有诊断项因写外设被写保护拦下（说明表配置未越界）");
    /* 临界区深度归零：上电/运行结束后没有遗留关中断，业务中断可以正常响应。 */
    CHECK(diag_port_crit_depth() == 0, "临界区进出配对，无泄漏（depth=%d）", diag_port_crit_depth());

    /* 再算一次工作区校验和，与上电后的值比较，确认分片测试没有留下脏数据。 */
    ram_sum_after = checksum(g_ram_ws, RAM_WS_BYTES);
    /* 运行期内存诊断只应在工作区内临时改写并恢复，不能改变最终内容。 */
    CHECK(ram_sum_before == ram_sum_after, "RAM 分片诊断后工作区内容原样恢复（0x%08x）", ram_sum_after);
    printf("\n");

    /* ---- C. 写保护自检：运行阶段直接试图写外设 ----
       前面 B 段确认库自己没写；本段反向验证“即使有人绕过库流程，直接调用底层写接口，
       运行阶段的写保护也必须拦住”。取第一组寄存器表的第一个寄存器做目标，
       先记下原值，写一个新值，再确认寄存器值没变且拦截计数加一。 */
    /* 即使绕过正常调度直接调用寄存器级接口，写保护也必须生效。 */
    printf("== C. 运行阶段写保护自检 ==\n");
    {
        const diag_reg_group_t *const *grp;
        uint32_t                n = 0;
        uint64_t                addr, before, after;

        /* diag_reg_groups 返回所有寄存器组；第一组是 dma，其第一个寄存器是 version。 */
        grp  = diag_reg_groups(&n);
        addr = grp[ 0 ]->base(0) + grp[ 0 ]->regs->addr; /* 注册表首组 = dma 的 version 寄存器 */
        before = diag_sim_val(addr);

        /* 故意在 RUN 阶段调用库的写入口：应被 DIAG_WRITE 拦下，硬件模型看不到写 */
        /* 故意写一个与当前值不同的字节，且该地址是 version 寄存器（原本只读）。 */
        writeb(0xAB, addr);

        /* 读回模拟寄存器当前值：若仍等于 before，说明写操作在到达模型前就被拦下。 */
        after = diag_sim_val(addr);
        CHECK(after == before, "RUN 阶段写外设被拦截，寄存器值未变（0x%lx）", (unsigned long)after);
        CHECK(diag_write_blocked_count() == 1, "拦截计数 = %llu（应恰为 1）",
              (unsigned long long)diag_write_blocked_count());
        CHECK(diag_sim_run_writes() == 0, "硬件模型侧的运行期写次数仍为 0");
    }
    printf("\n");

    /* ---- D. 故障注入：常量区被篡改 ----
       常量区诊断不真正写 ROM，而是按片计算 CRC 并与首次基准比较。
       这里人为翻转测试常量区的一个字节，模拟运行中代码/参数被位翻转篡改，
       然后继续推进运行期调度，期望在扫过该分片时报 ERR_CONST_RAM。 */
    printf("== D. 故障注入：运行期常量区被篡改 ==\n");
    g_rom_ws[ 128 ] ^= 0x01; /* 模拟位翻转 */
    {
        int found = 0;
        /* 最多再推进 400 个窗口，确保常量区所有分片都有机会被检查到。 */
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
        /* 必须返回常量区专属错误码，不能只报一个笼统的 RAM 错误。 */
        CHECK(found == ERR_CONST_RAM, "运行期检出常量区 CRC 漂移：%d (%s)", found, diag_strerror(found));
    }
    printf("\n");

    /* 打印累计统计，便于观察前文各段对每个诊断项的调用次数和耗时，不参与断言。 */
    print_item_stats();

    /* ---- E. 板级配置协商：裁剪 + 能力位 + 结构版本 ----
       板级配置决定三件事：
         1) 哪些外设通道存在（不存在的通道不建时间片，避免访问空洞地址）；
         2) 哪些外设允许上电阶段写（业务占用的组只做只读比对）；
         3) 功能级诊断的硬件前提是否具备（缺失 = 禁用，不算诊断错误）。
       本段用满配板确认“全部能力具备”时的行为，再制造缺件板确认能力位独立，
       最后验证结构版本不匹配时 diag_init 明确拒绝。 */
    printf("\n== E. 板级配置协商 ==\n");
    {
        const diag_board_conf_t *board = full_board();
        uint32_t                 n_before = 0, n_after = 0, i2, present = 0, absent = 0, feat_cnt = 0;
        const diag_item_info_t  *tbl;
        diag_board_conf_t        bad;
        int                      dma_idx = -1, gmac0_idx = -1, uart2_idx = -1, pwm2_idx = -1, pwm0_idx = -1;
        int                      feat_pwm_idx = -1;

        /* 记录未裁剪前的时间片数，后面与裁剪后数量做差值核对。 */
        diag_item_table(&n_before);

        /* 挂上行为模型：功能项 ready() 会到芯片层表里解析寄存器名（PWM 测量、
           ECC 计数等表项已按手册 V1.0 核对，不再需要模型认领），本段首次装载前
           先记录旧时间片数 n_before，用于下面核对“裁剪减少了多少片”。 */
        diag_sim_wire_board(board);

        memset(&cfg, 0, sizeof(cfg));
        cfg.window_us           = 600u;
        cfg.ram_bytes_per_slice = 512u;
        cfg.rom_bytes_per_slice = 4096u;
        cfg.group_mask          = DIAG_GRP_ALL;
        cfg.board               = board;
        /* 重新装载带板级裁剪的配置；成功后时间片表按新的允许通道列表和功能前提重建。 */
        err                     = diag_init(&port, &cfg);
        CHECK(err == 0, "带板级配置 diag_init 成功");

        /* 寄存器级裁剪：uart 12->2（-10）、spi 4->1（-3）、pwm 6->2（-4）= -17 片；
           功能级时间片是净增项，单独数出来一起核对，避免两个效应混在一个数里。
           计算关系：(原寄存器片数 + 新增功能片数) - 新总数 = 被裁掉的通道片数 17。 */
        /* 先数功能级时间片，再按名字定位几个关键寄存器级时间片，分别核对裁剪和阶段归属。 */
        tbl = diag_item_table(&n_after);
        for (i2 = 0; i2 < n_after; i2++)
        {
            if (strncmp(tbl[ i2 ].name, "feat_", 5) == 0)
            {
                feat_cnt++;
            }
        }
        CHECK((n_before + feat_cnt) - n_after == 17, "通道裁剪 17 片 + 功能片 %u 片：时间片 %u -> %u", feat_cnt,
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
        /* 下面几条确认不存在的通道确实没有建片：按名字在时间片表里找不到即为剔除。 */
        CHECK(uart2_idx < 0, "uart2 不在允许通道列表内，已剔除");
        /* pwm 只保留通道 0/1，pwm2 不在允许列表内；pwm0 在允许列表内且允许上电写。 */
        CHECK(pwm2_idx < 0, "pwm2 不在允许通道列表内，已剔除");
        CHECK((pwm0_idx >= 0) && (tbl[ pwm0_idx ].in_boot == 1), "pwm0 在允许列表内且 BOOT 允许写型自检");
        /* 功能级时间片：BOOT-only（in_run=0）且只在上电阶段执行，绝不进运行序列 */
        CHECK((feat_pwm_idx >= 0) && (tbl[ feat_pwm_idx ].in_run == 0) && (tbl[ feat_pwm_idx ].boot_only == 1),
              "feat_pwm_loop 建片且仅上电执行（in_run=%d boot_only=%d）",
              (feat_pwm_idx >= 0) ? (int)tbl[ feat_pwm_idx ].in_run : -1,
              (feat_pwm_idx >= 0) ? (int)tbl[ feat_pwm_idx ].boot_only : -1);
        /* dma 的业务占用策略是 boot_write=0：上电不做写型自检，但表内有只读项，
           所以运行期仍保留该组时间片，只做只读比对。 */
        CHECK((dma_idx >= 0) && (tbl[ dma_idx ].in_boot == 0) && (tbl[ dma_idx ].in_run == 1),
              "dma 业务占用：BOOT 排除(in_boot=%u)，RUN 因 CYCLE_READ 保留(in_run=%u)",
              (dma_idx >= 0) ? tbl[ dma_idx ].in_boot : 0xFF, (dma_idx >= 0) ? tbl[ dma_idx ].in_run : 0xFF);
        CHECK((gmac0_idx >= 0) && (tbl[ gmac0_idx ].in_boot == 0), "gmac0 BOOT 排除");

        /* 满配板应推导出全部能力位：十项功能前提都在，present 应等于 DIAG_FEAT_ALL。 */
        /* 能力位按板级配置逐项推导；present/absent 同时返回，便于上层了解为何禁用某项。 */
        CHECK(diag_board_features(&present, &absent) == 0, "能力协商可读");
        CHECK((present == DIAG_FEAT_ALL) && (absent == 0), "满配板：present=0x%03x absent=0x%03x", present, absent);

        /* 缺 PWM 环回与 SD 卡介质的板：对应能力位应为"缺失"而非报错，
           且不能连带把仍存在的板载 eMMC 也判成缺失（两类介质各自独立协商）。
           这说明能力协商是按功能逐项独立判断，不是“一缺全缺”的开关。 */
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

        /* 版本不符的结构必须拒绝，且不破坏已装载状态：
           板级结构开头有 size/version 两个字段，用于防止调用方用旧头文件误传新结构。 */
        bad           = *board;
        bad.version   = DIAG_BOARD_CONF_VERSION + 1u;
        cfg.board     = &bad;
        err           = diag_init(&port, &cfg);
        /* 版本不匹配时不能尝试解释新字段，必须直接拒绝，避免结构布局不同造成越界读。 */
        CHECK(err == ERR_DIAG_PARAM, "结构版本不符被拒：%d (%s)", err, diag_strerror(err));
    }
    printf("\n");

    /* ---- F. 参考板卡：MCC201 实配下的时间片与能力 ----
       本段把项目实际参考板（MCC201）的板级配置装进库里，检查：
         1) 裁剪后的时间片数量合理；
         2) 原理图已确认具备的功能能力位为 1；
         3) 标注“待确认/缺线/缺钩子”的功能按缺失处理，不报诊断错误；
         4) diag_board() 能回读当前绑定的板级配置指针。 */
    printf("== F. MCC201 主控板实配 ==\n");
    {
        uint32_t present = 0, absent = 0;

        /* 使用 MCC201 实际板级配置重新装载：板级表里标注了哪些通道存在、
           哪些外设业务占用禁止上电写、哪些功能前提待确认。 */
        memset(&cfg, 0, sizeof(cfg));
        cfg.window_us     = 600u;
        cfg.ram_bytes_per_slice = 512u;
        cfg.rom_bytes_per_slice = 4096u;
        cfg.group_mask    = DIAG_GRP_ALL;
        cfg.board         = &s_board_mcc201;
        err               = diag_init(&port, &cfg);
        CHECK(err == 0, "MCC201 板级配置 diag_init 成功");
        /* 板级配置中缺失的项按“禁用”处理，后面的能力位断言会逐项确认。 */

        print_plan("  -- 时间片规划 --");
        (void)diag_board_features(&present, &absent);
        printf("  能力位 present=0x%03x absent=0x%03x\n", present, absent);
        printf("  缺失项均为禁用（PWM 环回未走线 / SPI NOR 钩子未接 / ECC 装配待确认 / SDIO 介质待确认 / I2C 与 GPIO 对端清单待提供）\n");
        /* MCC201 板上 GMAC 有通道、UART 有通信口、HPET 可比对，这三项应具备前提。 */
        CHECK((present & DIAG_FEAT_GMAC_COMM) && (present & DIAG_FEAT_UART_COMM) && (present & DIAG_FEAT_HPET_CMP),
              "GMAC 内部回环 + UART 通信 + HPET 比对具备");
        /* 以下四项在 MCC201 上尚未确认/无环回线/无钩子，必须全部落在 absent 中。 */
        CHECK((absent & (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SPI_NOR | DIAG_FEAT_DDR_ECC | DIAG_FEAT_SDIO_RW)) ==
                  (DIAG_FEAT_PWM_LOOPBACK | DIAG_FEAT_SPI_NOR | DIAG_FEAT_DDR_ECC | DIAG_FEAT_SDIO_RW),
              "未确认项按缺失处理");
        /* 确认库内部保存的就是传入的板级配置指针，没有被复制成另一份不可比较的副本。 */
        CHECK(diag_board() == &s_board_mcc201, "diag_board() 回读当前绑定的板级配置");
    }
    printf("\n");

    /* ---- G. 功能级回环：主机模型真的把数据走了一圈 ----
       逐项证明两件事：
         1) 通路完好时该项判"通过"（不是被跳过）；
         2) 人为把这条通路弄坏时该项判"失败"，并给出对应错误码。
       只有 1 只能说明代码能跑完，只有 2 说明不了它没有恒真。两者都要。
       为什么需要行为模型：功能级诊断靠“发激励 -> 等待 -> 回读比对”判断硬件，
       普通寄存器表不会产生脉冲、I2C 应答、DMA 描述符回收或电平翻转，
       所以 port/host/sim/ 里每个外设都有简化模型，测试才能既看到健康通过，
       又能用 SIM_FAULT_* 指定某一步出错来验证失败路径。 */
    printf("== G. 功能级回环与故障注入（满配板 + 行为模型）==\n");
    {
        const diag_board_conf_t *board = full_board();
        uint32_t                 feat_cnt = 0;
        diag_run_stat_t          gst;
        /*
         * 故障注入清单：每行说明“注入哪一种故障 + 期望错误码 + 哪个阶段检出”。
         * in_run=0 表示该项是仅上电执行的一次性功能诊断，故障在 diag_boot_diag 检出；
         * in_run=1 表示该项在运行期持续观测（如 HPET 停走、ECC 单比特错误增长），
         * 上电无故障通过后，需要再推进运行期分片才能在后续窗口发现异常。
         */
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

        /* G0. 无故障：满配板上电全诊断必须干净通过。
           feat_cnt 统计名称以 feat_ 开头的时间片，确认十项功能诊断确实建片并排入上电流程；
           如果某一项因为前提没挂上而被静默跳过，这个数就会小于 10。
           boot_modelled_board 会在每次启动前重新 seed 模拟器并挂接行为模型，
           保证上电过程的输入状态与第一次完全一致。 */
        /* G0 先跑无故障基准：确认满配板加行为模型时全部功能诊断都能通过。 */
        err = boot_modelled_board(&port, board, 0u, &feat_cnt);
        diag_run_status(&gst);
        /* 首错应为 0；若不是，diag_strerror 会指出是哪一项诊断失败。 */
        CHECK(err == 0, "满配板 + 行为模型：上电全诊断通过（首错=%d %s）", err, diag_strerror(err));
        /* 满配板应恰好建出 10 项功能级时间片（PWM/UART/I2C/GPIO/GMAC/NOR/介质/HPET/ECC 等）。 */
        CHECK(feat_cnt == 10, "十项功能级时间片全部建出并参与上电诊断（实际 %u 项）", feat_cnt);
        /* 自观测计数为零说明功能项虽然返回成功，却没有真正发激励或采样，属于“假通过”。 */
        CHECK(diag_feat_pwm_counts() > 0, "PWM 环回实测到周期锁存值 %llu（≈src_clk/freq，环回确有信号过来）",
              (unsigned long long)diag_feat_pwm_counts());
        /* I2C 也应真实发起一次事务所访问的从设备，而不是只看配置表就返回通过。 */
        CHECK(diag_feat_i2c_probed() == 1, "I2C 实际发起事务的从设备数 = %u", diag_feat_i2c_probed());
        /* 功能级诊断都在 BOOT 阶段完成，写操作不会进入运行阶段，所以写保护计数应为 0。 */
        CHECK(diag_write_blocked_count() == 0, "功能级诊断没有被写保护拦下（说明都在 BOOT 内完成）");
        printf("  上电耗时 %llu us，硬件模型写次数 %llu\n", (unsigned long long)gst.boot_span_us,
               (unsigned long long)diag_sim_writes());

        /* 运行序列在无故障时也必须一轮轮跑得完，且不写外设：
           连续 40 个窗口足以覆盖多轮，若运行期只读监控误报，这里会立即失败。 */
        diag_sim_clear_run_counters();
        err = run_until_error(40u);
        diag_run_status(&gst);
        /* 无故障运行期必须保持安静：40 个窗口覆盖多轮后仍无错误返回。 */
        CHECK(err == 0, "无故障满配板：运行期诊断连续 40 个窗口未误报（误报=%d）", err);
        CHECK(diag_sim_run_writes() == 0, "运行阶段对外设写次数 = %llu（必须为 0）",
              (unsigned long long)diag_sim_run_writes());

        /* G1..n 逐项注入：每次重新 seed 模拟器，保证上一项故障不影响下一项；
           注入后先跑上电流程；若该项标记为 in_run，且上电未发现异常，再推进运行期分片。 */
        for (ci = 0; ci < sizeof(cases) / sizeof(cases[ 0 ]); ci++)
        {
            int found;

            found = boot_modelled_board(&port, board, cases[ ci ].fault, NULL);
            if (cases[ ci ].in_run && (found == 0))
            {
                found = run_until_error(60u);
            }
            /* 必须返回该项专属错误码，不能只返回通用错误，否则无法定位是哪条通路坏了。 */
            CHECK(found == cases[ ci ].expect, "%-24s -> %d (%s)", cases[ ci ].what, found, diag_strerror(found));
            diag_sim_fault_all(0);
        }
        /* G 段结束：逐项故障注入全部命中预期错误码，且每次故障后都清空注入位。 */
        printf("\n");
    }

    /* ---- H. 接口误用与参数边界（负向用例）----
       每条只破坏一处配置：diag_init 必须明确拒绝（返回 ERR_DIAG_PARAM），而不是带着坏配置继续跑。
       拒绝之后上一次成功装载的配置必须原样还在：移植方最难发现的错误是"改了没生效"。
       本段按四类展开：
         H1 端口必填项缺失、工作区长度不对齐/太短、结构头非法；
         H2 配置字段给 0 或超上限时的缺省回填语义（这些应当成功而不是报错）；
         H3 公开的工作区参数自检接口逐项拒绝非法形状；
         H4 多通道外设越界通道必须报错，合法通道不误报；
         H5 坏配置被拒后，原时间片表、板级绑定和调度能力保持不变。 */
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

        /* H1 端口必填项与工作区对齐：
           端口五项（时基、临界区进入/退出、RAM、ROM）缺一不可；长度必须 8 字节对齐，
           RAM 还必须能容纳一个最大分片，否则内存诊断无法安全备份和恢复。
           下面对每一项只改坏一个字段，确认 diag_init 立即返回 ERR_DIAG_PARAM。 */
        e = diag_init(NULL, &cfg);
        CHECK(e == ERR_DIAG_PARAM, "端口指针为 NULL -> %d (%s)", e, diag_strerror(e));

        /* 时基是时间窗计算和 HPET 比对的依据，缺失时无法判断耗时，必须拒绝。 */
        p = port;
        p.now_us = NULL;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "端口缺 now_us 时基被拒");
        /* 临界区两个回调必须成对提供，否则无法保证备份-改写-恢复过程不被打断。 */
        p = port;
        p.crit_enter = NULL;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "端口缺 crit_enter 被拒");
        p = port;
        p.crit_exit = NULL;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "端口缺 crit_exit 被拒");
        /* RAM/ROM 工作区基址为 0 或长度不对齐，都无法按 64 位单元安全访问。 */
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

        /* 分片大小是内存诊断每次备份/改写/校验的块大小，必须是 8 的倍数。 */
        c = cfg;
        c.ram_bytes_per_slice = 516u;
        CHECK(diag_init(&port, &c) == ERR_DIAG_PARAM, "RAM 分片大小非 8 倍数被拒");
        c = cfg;
        c.rom_bytes_per_slice = 4092u;
        CHECK(diag_init(&port, &c) == ERR_DIAG_PARAM, "常量区分片大小非 8 倍数被拒");

        /* 板级结构头两个字段：版本不符 E 段已测，这里测 size 偏小（调用方用的是旧头文件）。
           size 让库能判断调用方传入的结构到底有多大，避免读取到结构体之外的字段。 */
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

        /* H2 缺省回填：这些不是错误，必须成功，并按库内缺省生效（可观测点：预计耗时）。
           设计原则：运行参数给了非法或超范围值时，按安全缺省回填，而不是让移植方
           在启动阶段因为一个可修正的配置就完全无法建立诊断。 */
        /* cfg=NULL 表示全部用库内缺省：时基/工作区来自 port，时间参数取默认值。 */
        CHECK(diag_init(&port, NULL) == 0, "cfg 传 NULL 时按缺省装载");
        /* 通过查找 ram 时间片的 est_us，反推缺省配置是否真的按 512B 分片生效。 */
        tbl = diag_item_table(&n_now);
        est = 0;
        for (k = 0; (uint32_t)k < n_now; k++)
        {
            if (strcmp(tbl[ k ].name, "ram") == 0)
            {
                est = tbl[ k ].est_us;
            }
        }
        /* 用时间片表里的预计耗时断言缺省分片确实生效：512B/片对应 40us。 */
        CHECK(est == 40u, "缺省 RAM 分片 512B -> 预计 40us/片（实测 %u）", est);

        c = cfg;
        c.board = NULL;
        c.ram_bytes_per_slice = RAM_DIAG_MAX_SLICE + 64u;
        /* 分片超过内部备份缓冲上限时不能按原值分配，必须回落到安全缺省 512B。 */
        /* 超上限时回落到 512B 缺省，既保证能装载，也保证备份缓冲不越界。 */
        CHECK(diag_init(&port, &c) == 0, "RAM 分片超 GALPAT 缓冲上限：回落缺省而非报错");
        /* 再看一次 ram 的预计耗时，确认回落后仍是 40us/片（512B）。 */
        tbl = diag_item_table(&n_now);
        est = 0;
        for (k = 0; (uint32_t)k < n_now; k++)
        {
            if (strcmp(tbl[ k ].name, "ram") == 0)
            {
                est = tbl[ k ].est_us;
            }
        }
        CHECK(est == 40u, "超上限分片实际按缺省 512B 生效（预计 %u us）", est);

        c = cfg;
        c.board     = NULL;
        c.window_us = 0u;
        /* window_us=0 会让调度无法判断时间预算，按缺省 1000us 处理。 */
        CHECK(diag_init(&port, &c) == 0, "window_us=0 回落缺省 1000us 而非报错");

        c = cfg;
        c.board      = NULL;
        c.group_mask = 0u;
        /* group_mask 为 0 时按“全组”处理，避免移植方漏填导致一项诊断都不跑。 */
        CHECK(diag_init(&port, &c) == 0, "group_mask=0 被当作全组而非什么都不诊断");
        (void)diag_item_table(&n_zero);
        c = cfg;
        c.board      = NULL;
        c.group_mask = DIAG_GRP_ALL;
        /* 显式全组与 group_mask=0 的缺省语义应等价，建片数必须相同。 */
        CHECK(diag_init(&port, &c) == 0, "显式 DIAG_GRP_ALL 装载");
        /* 对比 group_mask=0 与显式全组两种写法的建片数必须相同。 */
        (void)diag_item_table(&n_now);
        CHECK(n_zero == n_now, "group_mask=0 与 DIAG_GRP_ALL 建片数一致（%u vs %u）", n_zero, n_now);

        /* H3 工作区参数自检是公开接口：业务在建表前可自查，逐条给出不合法形状。
           先构造一份完全合法的参数确认能通过，再每次只改坏一个字段，确认逐项报错。 */
        memset(&rd, 0, sizeof(rd));
        rd.mdb.addr     = (uint64_t)(uintptr_t)g_ram_ws;
        rd.mdb.len      = RAM_WS_BYTES;
        rd.mdb.mode     = ST_CYCLE_MODE;
        rd.mdb.diagSize = 512u;
        rd.mdb.remainSize = RAM_WS_BYTES;
        rd.method       = GALPAT_MODE;
        CHECK(diag_ram_param_check(&rd) == 0, "合法的 RAM 工作区参数通过自检");
        /* 以下每条只破坏一个约束，避免多个错误混在一起看不出是哪一个检查生效。 */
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
           ERR_DIAG_RANGE，属码表一致性待收敛项（见 docs/代码清单.xlsx「问题与改动」）。
           表中每个设备给出“通道总数、越界通道号=总数、期望错误码”，同时验证合法通道 0 不报错。 */
        {
            static const struct
            {
                const char *name;
                int       (*fn)(uint64_t, diag_phase_t);
                uint32_t   chans;
                int        code;
            } devs[] = {
                { "uart", diag_uart_reg, 12u, ERR_DIAG_RANGE      },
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
            /* 这些直接调用都发生在 RUN 阶段，任何写动作都必须被写保护拦下；
               拦截计数不增加说明表里的只读项没有偷偷写寄存器。 */
            CHECK(diag_write_blocked_count() == blocked, "运行阶段直接调用寄存器级入口也没有写外设（拦截增量 %llu）",
                  (unsigned long long)(diag_write_blocked_count() - blocked));
        }

        /* H5 坏配置被拒之后，装载状态必须停在上一次成功值（时间片表 + 板级绑定）。
           这里先成功装载 MCC201 配置并记录表长度与板级指针，再故意传坏端口，
           然后确认表长度、板级指针和调度能力都与拒绝前一致。 */
        CHECK(diag_init(&port, &cfg) == 0, "重新装载 MCC201 配置作为对照基准");
        cur   = diag_board();
        (void)diag_item_table(&n_ref);
        p = port;
        p.now_us = NULL;
        CHECK(diag_init(&p, &cfg) == ERR_DIAG_PARAM, "坏端口配置被拒");
        (void)diag_item_table(&n_now);
        /* 三条状态保持断言：时间片数不变、板级绑定指针不变、调度仍能正常推进。 */
        CHECK(n_now == n_ref, "被拒之后时间片表长度不变（%u -> %u）", n_ref, n_now);
        CHECK(diag_board() == cur, "被拒之后板级绑定仍指向上一次成功的配置");
        /* 最后确认调度接口没有被这次失败污染：用原配置继续推进应返回 0。 */
        CHECK(diag_run_step() == 0, "被拒之后原有配置仍可正常调度");
        printf("\n");
    }

    /* ---- I. 运行序列完整性与重复执行一致性（交付-1 的调度规则）----
       H 段证明"坏配置进不来"，I 段证明"好配置跑得住"：
       一整轮的每个时间片都被执行到、重复上电建片逐项一致、时间窗不满足时既不卡死也不隐瞒。
       本段分五步：
         I1：跑满一整轮，确认每个运行期时间片都被执行到、无超窗、无写入；
         I2：对同一块板再次上电，确认时间片表逐项一致且滚动基准已复位不误报；
         I3：把时间窗压到比单片还小，确认调度每窗至少推进一片并如实记录超窗；
         I4：钉死 PCI_ADDR 的 ECAM 槽位口径（配置头偏移 0x10 取 BAR0，2026-12 板端首测教训）；
         I5：扰动多通道 CYCLE_READ 寄存器后重上电，验证上电收尾重采基准且运行期无周期误报。 */
    printf("== I. 运行序列完整性与重复执行一致性 ==\n");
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

        /* I1 一整轮全覆盖：
           先统计表内 in_run 项的个数和预计耗时之和，再实际推进到“本轮结束”标志出现。 */
        tbl = diag_item_table(&n);
        for (i2 = 0; i2 < n; i2++)
        {
            if (tbl[ i2 ].in_run)
            {
                run_items++;
                est_sum += tbl[ i2 ].est_us;
            }
        }
        /* 记录本轮时间片表指纹，I2 第二次上电后重新计算一次做比较。 */
        fp1 = table_fingerprint();
        diag_run_status(&ist);
        /* 调度器报告的预计总耗时应当等于各运行片预计耗时之和，说明预算计算没有漏项。 */
        CHECK(ist.est_total_us == est_sum, "本轮预计耗时 = 各运行片 est_us 合计（%u vs %u us）", ist.est_total_us,
              est_sum);

        diag_sim_clear_run_counters();
        do
        {
            err = diag_run_step();
            steps++;
            diag_run_status(&ist);
        } while ((err == 0) && (ist.round_done == 0) && (steps < 400u));

        /* 正常板卡跑完一整轮不应出现任何错误，否则运行期监控会干扰业务判断。 */
        CHECK(err == 0, "跑满一整轮没有误报（用了 %u 个窗口，错误 %d %s）", steps, err, diag_strerror(err));
        /* 调度器内部运行序列长度应等于时间片表中 in_run=1 的项数，不能漏片或多片。 */
        CHECK(ist.slice_total == run_items, "运行序列长度 = 表内 in_run 项数（%u vs %u）", ist.slice_total, run_items);
        CHECK(ist.round_done == 1, "第 %u 个调度窗口收尾一整轮（slice_total=%u）", steps, ist.slice_total);
        CHECK(ist.slice_pos == 0, "一轮结束后当前位置复位（slice_pos=%u / total=%u）", ist.slice_pos, ist.slice_total);
        CHECK(ist.rounds >= 1u, "完成轮数计数 = %u", ist.rounds);

        /* 逐个检查运行期时间片的累计统计：至少执行过一次且没有报错，才算“被覆盖”。 */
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
        /* 本段前面用 2000us 窗口装载满配板，最大单窗口实测不能超过这个上限。 */
        CHECK(ist.max_span_us <= 2000u, "最大单窗口 %llu us 不超过配置窗口 2000 us",
              (unsigned long long)ist.max_span_us);
        CHECK(diag_sim_run_writes() == 0, "整轮运行期对外设写次数 = %llu（必须为 0）",
              (unsigned long long)diag_sim_run_writes());

        /* I2 重复上电一致性：带滚动基准的功能项（ECC 计数 / HPET 比对 / PWM 环回）
           必须在上电时复位基准，否则第二次上电会拿上一轮的采样做差而误报。
           这里不重新构造板级对象，只重新 seed 模拟器并再走一次完整上电流程。 */
        /* 第二次上电前重新 seed 模拟器，模拟真实断电重启：上一轮采集的计数/时间
           不能残留，否则滚动比对会把正常值误判成漂移。 */
        err = boot_modelled_board(&port, board, 0u, NULL);
        CHECK(err == 0, "同一块板第二次上电仍然通过（滚动基准已复位，首错 %d %s）", err, diag_strerror(err));
        fp2 = table_fingerprint();
        (void)diag_item_table(&n2);
        CHECK(n2 == n, "第二次上电时间片数不变（%u -> %u）", n, n2);
        /* 指纹覆盖每片的名称、类别、阶段归属、预计耗时；哈希一致说明建片过程可重复。 */
        CHECK(fp1 == fp2, "第二次上电的片名/类别/阶段归属/预计耗时逐项一致（指纹 0x%08x）", fp2);

        /* I3 时间窗预算的下界行为：窗口比多数单片预计耗时还小时，
           调度必须"每窗至少推进一片"（不能原地空转），并且把超窗如实记下来。
           window_us=60 远小于部分功能项耗时，这里重点检查“不死循环、不隐瞒超时”两个底线。 */
        memset(&sc, 0, sizeof(sc));
        sc.window_us           = 60u;
        sc.ram_bytes_per_slice = 512u;
        sc.rom_bytes_per_slice = 4096u;
        sc.group_mask          = DIAG_GRP_ALL;
        sc.board               = board;
        err                    = diag_init(&port, &sc);
        /* 过小时间窗不应被当成参数错误拒绝，否则现场调参时无法先装载再观察。 */
        CHECK(err == 0, "极小时间窗仍可装载：预算是运行期观测项，不是参数错误");
        /* 记录装载后的初始调度状态，再逐个窗口观察当前位置是否前进。 */
        diag_run_status(&ist);
        for (win = 0; win < 20u; win++)
        {
            pos_before = ist.slice_pos;
            err        = diag_run_step();
            diag_run_status(&ist);
            /* 只要当前位置变化或本轮刚结束，就认为该窗口推进了至少一个时间片。 */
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
        /* 即使单片预计耗时超过窗口，也不能原地卡住：每个窗口至少推进一片。 */
        CHECK(advanced == 20, "每个窗口都至少推进一个时间片（推进 %d/20）", advanced);
        /* 既然窗口明显不够用，超窗计数就必须大于 0，证明库没有把超时藏起来。 */
        CHECK(ist.overrun > 0, "窗口不够用时超窗被如实记账（overrun=%llu）", (unsigned long long)ist.overrun);

        /* I4 PCI_ADDR 口径钉死（2026-12 板端首测教训）：ECAM 槽位必须取配置头偏移
           0x10（BAR0）而不是槽位开头（0x00 是厂商/设备 ID），语义与 mci 主控工程一致。
           首版少加 0x10 导致所有走 PCI 窗口的外设寻址异常，此断言防止口径再次漂移。 */
        CHECK(diag_pci_cfg_addr(2, 0) == 0x800000001a001010ULL, "PCI_ADDR 取 BAR0 偏移 0x10（dev=2,func=0）");
        CHECK(diag_pci_cfg_addr(9, 0) == 0x800000001a004810ULL, "PCI_ADDR 根复合体槽位与板测日志地址一致（dev=9）");
        CHECK(diag_pci_cfg_addr(0, 1) == 0x800000001a000110ULL, "PCI_ADDR 功能号位不参与设备号（dev=0,func=1）");

        /* I5 上电收尾重采基准（板测误报回归）：bootloader/业务在上电诊断前把带
           CYCLE_READ 的寄存器配成非默认值时，INIT_VALUE 会在上电阶段报一次初值错，
           但运行期不得再因“基准≠真实值”对同一状态反复误报——上电诊断收尾会按真实
           寄存器状态重采基准。这里把 uart0 IER 扰动为 0x5（板测 console 实际值），
           预期：上电报 ERR_UART_REG_INIT_VAL，随后整轮运行期无 uart 周期误报。 */
        {
            diag_config_t mc;

            diag_sim_seed();
            diag_sim_wire_board(board);
            diag_sim_fault_all(0);
            diag_sim_force(TO_UNCAC(0x1fe001e0) + 0x1, 0x5); /* uart0 IER：引导已开启接收中断 */

            memset(&mc, 0, sizeof(mc));
            mc.window_us           = 2000u;
            mc.ram_bytes_per_slice = 512u;
            mc.rom_bytes_per_slice = 4096u;
            mc.group_mask          = DIAG_GRP_ALL;
            mc.board               = board;
            err                    = diag_init(&port, &mc);
            CHECK(err == 0, "I5 前置：扰动后仍能装载");
            err = diag_boot_diag();
            CHECK(err == ERR_UART_REG_INIT_VAL, "扰动 uart0 IER 后上电报初值错（实际 %d %s）", err, diag_strerror(err));

            steps = 0;
            do
            {
                err = diag_run_step();
                steps++;
                diag_run_status(&ist);
            } while ((err == 0) && (ist.round_done == 0) && (steps < 400u));
            CHECK(err == 0, "上电收尾重采基准后整轮运行无周期误报（跑 %u 窗，错误 %d %s，最近片 %s）", steps, err,
                  diag_strerror(err), ist.last_item);
        }

        printf("\n");
    }

    /* ---- J. 错误码表自洽：每个码都要有可读描述，否则现场只看到裸数字（对应「错误码清单」表）----
       错误码是现场日志和验收报告的主要线索。本段遍历 0~ERR_END-1，确认每个码都能
       查到非 unknown 的描述；同时检查 0 号、上溢码和负数码都有固定回退文本，
       避免查表越界或返回空指针导致日志打印崩溃。 */
    printf("== J. 错误码描述覆盖 ==\n");
    {
        int code, missing = 0;

        /* 0 号表示成功，描述必须固定为 no error，日志/验收报告依赖这个约定。 */
        CHECK(strcmp(diag_strerror(0), "no error") == 0, "0 号描述为 no error（实际 %s）", diag_strerror(0));
        /* 逐个错误码查表：若返回 unknown，说明枚举加了码但描述表漏了一行。 */
        for (code = 1; code < ERR_END; code++)
        {
            if (strcmp(diag_strerror(code), "unknown diagnostic error") == 0)
            {
                printf("  缺描述的错误码：%d\n", code);
                missing++;
            }
        }
        CHECK(missing == 0, "全部 %d 个错误码都有可读描述（缺 %d 个）", (int)ERR_END - 1, missing);
        /* 越界错误码必须回退到固定文本，不能访问描述表之外的内存。 */
        CHECK(strcmp(diag_strerror(ERR_END), "unknown diagnostic error") == 0, "上溢码回落 unknown，不越界读表");
        CHECK(strcmp(diag_strerror(-1), "unknown diagnostic error") == 0, "负数码回落 unknown，不越界读表");
        printf("\n");
    }

    /* 全部测试段结束：打印总结并返回进程退出码，0 表示所有断言通过。
       任一 CHECK 失败都会让 g_fail 大于 0，CI 和开发者据此判断是否需要修复。
       这里统一从单一出口返回，避免某个分支提前退出时漏掉失败项汇总；
       main_host.c 与 main_board.c 展示的调用顺序正是本文件验证过的顺序。 */
    /* 到此处 A~J 各段均已执行：A/B/C/D 验证底层寄存器与内存硬约束，
       E/F 验证板级裁剪，G 验证每项功能诊断双向成立，H/I/J 验证接口、调度与错误码。
       后续新增诊断项时，除在 G 段补“健康通过 + 故障注入失败”外，还要同步更新
       docs/代码清单.xlsx 和文件头部的合同需求映射，保持测试与验收说明一致。 */
    printf("\n结果：%s（失败项 %d）\n", (g_fail == 0) ? "全部通过" : "存在失败", g_fail);
    return (g_fail == 0) ? 0 : 1;
}
