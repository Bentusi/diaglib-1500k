/**************************************************************************************************
 * Filename:   board_template_conf.c
 * Purpose:    LS2K1500 开发板默认板级配置：上电即开启全部诊断功能，包括各路回环
 *             （PWM 时钟环回、GMAC 内部回环、UART 内部环回、GPIO 直连对、I2C 从设备探测）。
 *             换板卡时复制本文件按原理图改表；每一项的"缺省=禁用"语义见 diag_config.h 第 3 段。
 *             用法：diag_config_t.board = &g_diag_board_template; 然后 diag_init()。
 *
 *             开启口径：
 *               - 外设不裁剪（periphs=NULL）：所有通道可用且 BOOT 阶段允许写型自检；
 *               - 十个功能级诊断前提全部按开发板典型接法给出（见下方逐项注释）；
 *               - 需要板级驱动的钩子（SPI NOR 擦写读、SDIO/eMMC 读写）在此文件定义为
 *                 弱符号：未接入驱动时用弱实现占位（返回失败），接入工程既有 flash/mmc
 *                 驱动后以同名强符号覆盖即真实生效，无需改本文件。
 * 合同需求:   对硬件设计的要求集中在此：R1.2/R4.1/R4.2/R5.2/R6.2/R7.3/R8.3/R9.2/R10.2/R11.2/R12.2 的板级前提与参数模板
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include <stddef.h>

#include "diaglib/diag_config.h"
#include "diaglib/diag_io.h"

/*
 * ---- 驱动钩子（弱符号）----
 * 下面三个介质类诊断（SPI NOR、SDIO、eMMC）必须走板级驱动才能触碰介质。
 * 本文件提供返回失败的弱实现，保证独立链接可编译；工程接入真实驱动时定义
 * 同名强函数即可覆盖（erase/write/read 返回 0=成功，非 0=失败）。
 * 注意：SPI NOR 在控制器未初始化时库内自动按"前提不足"跳过，不算故障；
 *       SDIO/eMMC 只要配置齐备就会执行，钩子未接入时上电诊断会报对应功能错误。
 */

/* SPI NOR（板上 GD25Q 系列）擦除/写入/读取/毫秒延时钩子 */
__attribute__((weak)) int board_nor_erase(uint32_t addr)
{
    (void)addr;
    return -1; /* 弱实现：驱动未接入 */
}

__attribute__((weak)) int board_nor_write(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    (void)addr;
    (void)buf;
    (void)len;
    return -1;
}

__attribute__((weak)) int board_nor_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    (void)addr;
    (void)buf;
    (void)len;
    return -1;
}

__attribute__((weak)) void board_nor_delay_ms(uint32_t ms)
{
    (void)ms; /* 驱动接入前忙等无意义，直接返回 */
}

/* SDIO 介质（SD 卡座）写/读/毫秒延时钩子，按块号访问 */
__attribute__((weak)) int board_sdio_write(uint32_t blk, const uint8_t *buf, uint32_t len)
{
    (void)blk;
    (void)buf;
    (void)len;
    return -1;
}

__attribute__((weak)) int board_sdio_read(uint32_t blk, uint8_t *buf, uint32_t len)
{
    (void)blk;
    (void)buf;
    (void)len;
    return -1;
}

__attribute__((weak)) void board_sdio_delay_ms(uint32_t ms)
{
    (void)ms;
}

/* 板载 eMMC 写/读/毫秒延时钩子，按块号访问 */
__attribute__((weak)) int board_emmc_write(uint32_t blk, const uint8_t *buf, uint32_t len)
{
    (void)blk;
    (void)buf;
    (void)len;
    return -1;
}

__attribute__((weak)) int board_emmc_read(uint32_t blk, uint8_t *buf, uint32_t len)
{
    (void)blk;
    (void)buf;
    (void)len;
    return -1;
}

__attribute__((weak)) void board_emmc_delay_ms(uint32_t ms)
{
    (void)ms;
}

/*
 * GMAC 内部回环的描述符环与报文缓冲：取 PCIe 设备 4 窗口里的 8KB 非缓存段。
 * 该段开发板上无设备占用，可安全用作回环比对内存；集成到业务工程前仍须
 * 与本工程内存图核对，确保与业务 DMA 段不重叠。
 */
#define BOARD_GMAC_DESC_BASE (TO_UNCAC(0x24000000ULL))
#define BOARD_GMAC_BUF_BASE  (TO_UNCAC(0x24001000ULL))

/* ---- CPU 时钟环回：PWM0 输出方波 → PWM1 脉冲测量比对 ----
   开发板 PWM0/PWM1 直连（跳线帽/走线）。判定按手册 §17.4.2 的周期锁存模式：
   slave 置 CTRL.CAPTE 后，full_buffer 锁存一个输入周期的时钟数，
   期望值 = src_clk_hz/freq_hz = 100000（1kHz 方波、100MHz 输入时钟）；
   ±1 时钟量化仅 10ppm，容差取 10000ppm 留裕量，上板按实测抖动收严。
   门控 2ms 恰好覆盖 2 个输入周期（锁存有效性下限，见 diag_feat_pwm.c 前提 6）。 */
static const diag_pwm_loop_conf_t s_pwm_loop = {
    .master_ch  = 0u,
    .slave_ch   = 1u,
    .freq_hz    = 1000u,
    .tol_ppm    = 10000u,
    .src_clk_hz = 100000000u, /* 南桥 PWM 输入时钟典型 100MHz，随时钟树确认 */
    .gate_us    = 2000u,
};

/* ---- SPI NOR：SPI0 片选 0 上的板载 NOR ----
   诊断扇区取 16MB 尾部往前 64KB 起的两段 4KB 扇区，避开低地址固件区；
   分区表确定后（参数区 USER_PARA 位置）需要再核对一次不重叠。 */
static const diag_spiflash_conf_t s_spi_nor = {
    .bus_ch    = 0u,
    .cs        = 0u,
    .diag_base = 0x00FF0000u,
    .diag_len  = 8192u,
    .blk_len   = DIAG_SPI_NOR_DEF_BLK,
    .erase     = board_nor_erase,
    .write     = board_nor_write,
    .read      = board_nor_read,
    .delay_ms  = board_nor_delay_ms,
};

/* ---- DDR ECC：开发板 ECC 位颗粒已贴装、bootloader 内存训练默认使能 ----
   cnt_base=0 用芯片层默认错误计数寄存器；ce_warn=0 表示可纠错错误只要求不增长。 */
static const diag_ecc_conf_t s_ecc = {
    .present  = 1u,
    .cnt_base = 0u,
    .ce_warn  = 0u,
};

/* ---- GMAC 通信：验收口径 = MAC 内部回环（发包-收包 CRC 比对，不出芯片）---- */
static const diag_gmac_comm_conf_t s_gmac_comm = {
    .mode      = DIAG_GMAC_INTERNAL_LB,
    .ch        = 0u,
    .phy_addr  = DIAG_BOARD_NO_CH,
    .desc_base = BOARD_GMAC_DESC_BASE,
    .desc_cnt  = DIAG_GMAC_DEF_DESC_CNT,
    .buf_base  = BOARD_GMAC_BUF_BASE,
    .buf_len   = DIAG_GMAC_DEF_BUF_LEN,
};

/* ---- UART 通信：开发板 UART0~3 上电阶段全部做内部环回（LCR.LOOP 自发自收）----
   内部环回不出芯片、与波特率无关，要求该口 BOOT 阶段未被业务持有；
   业务启动后改配 DIAG_UART_TRAFFIC_WATCH 可切为只读流量监控。 */
static const diag_uart_comm_conf_t s_uart_comms[] = {
    { 0u, DIAG_UART_INTERNAL_LB },
    { 1u, DIAG_UART_INTERNAL_LB },
    { 2u, DIAG_UART_INTERNAL_LB },
    { 3u, DIAG_UART_INTERNAL_LB },
};

/* ---- I2C 通信：开发板 I2C0 总线上的 EEPROM（24Cxx，7-bit 地址 0x50）----
   探测寄存器 0x00 写入模板 0xA5 后按全位回读比较；总线 1 或其余从设备
   （RTC/温度传感器）按实贴情况往表里追加。 */
static const diag_i2c_slave_t s_i2c_slaves[] = {
    { .bus_ch = 0u, .addr = 0x50u, .reg = 0x00u, .pattern = 0xA5u, .mask = 0xFFu },
};

/* ---- GPIO 直连对：开发板 GPIO0 输出 → GPIO1 输入（跳线帽直连）----
   两端方向由诊断库配置：输出翻转、输入采样，不构成闭环的单网络不能填入。 */
static const diag_gpio_pair_t s_gpio_pairs[] = {
    { .out_dev = DIAG_GPIO_DEV_NODE, .out_pin = 0u, .in_dev = DIAG_GPIO_DEV_NODE, .in_pin = 1u },
};

/* ---- HPET 定时精度比对：主计数器 100MHz vs 移植层时基，纯只读 ----
   容差 1000ppm 覆盖两片时钟源偏差，上板按实测收紧。 */
static const diag_hpet_cmp_conf_t s_hpet_cmp = {
    .cnt_hz    = DIAG_HPET_CNT_DEF_HZ,
    .tol_ppm   = 1000u,
    .window_us = 1000u,
};

/* ---- SDIO / eMMC 介质读写：诊断保留区避开文件系统元数据与固件区 ----
   起始按块号计（SDIO 从块 0x1000、eMMC 从块 0x2000 起各划 1KB），
   介质需由业务驱动完成上电初始化后钩子才能成功。 */
static const diag_media_conf_t s_sdio_media = {
    .ch        = 0u,
    .diag_base = 0x00001000u,
    .diag_len  = 1024u,
    .blk_len   = DIAG_MEDIA_DEF_BLK,
    .write     = board_sdio_write,
    .read      = board_sdio_read,
    .delay_ms  = board_sdio_delay_ms,
};

static const diag_media_conf_t s_emmc_media = {
    .ch        = 0u,
    .diag_base = 0x00002000u,
    .diag_len  = 1024u,
    .blk_len   = DIAG_MEDIA_DEF_BLK,
    .write     = board_emmc_write,
    .read      = board_emmc_read,
    .delay_ms  = board_emmc_delay_ms,
};

/*
 * 开发板默认满配：十项功能级诊断前提全部给出。
 * periphs 填 NULL = 不裁剪（全通道可用 + BOOT 允许写型自检），与"默认开启全部诊断"一致；
 * 业务占用某外设后必须回来登记通道与写许可，不能保持全开。
 */
const diag_board_conf_t g_diag_board_template = {
    .size          = sizeof(diag_board_conf_t),
    .version       = DIAG_BOARD_CONF_VERSION,

    .periphs       = NULL, /* 开发板默认不裁剪：所有通道 + BOOT 允许写 */
    .periph_cnt    = 0u,

    .pwm_loop      = &s_pwm_loop,
    .spi_nor       = &s_spi_nor,
    .ecc           = &s_ecc,
    .gmac_comm     = &s_gmac_comm,
    .uart_comms    = s_uart_comms,
    .uart_comm_cnt = sizeof(s_uart_comms) / sizeof(s_uart_comms[ 0 ]),
    .i2c_slaves    = s_i2c_slaves,
    .i2c_cnt       = sizeof(s_i2c_slaves) / sizeof(s_i2c_slaves[ 0 ]),
    .gpio_pairs    = s_gpio_pairs,
    .gpio_cnt      = sizeof(s_gpio_pairs) / sizeof(s_gpio_pairs[ 0 ]),
    .hpet_cmp      = &s_hpet_cmp,
    .sdio_media    = &s_sdio_media,
    .emmc_media    = &s_emmc_media,
};
