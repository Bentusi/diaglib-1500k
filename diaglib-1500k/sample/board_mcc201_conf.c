/**************************************************************************************************
 * Filename:   board_mcc201_conf.c
 * Purpose:    MCI3R AMC01 主控板（MCC201，LS2K1500）的板级配置参考实现。
 *             依据 docs/hardware_design/schematics/MCC201 各页整理；
 *             标注 [待确认] 的项在装配状态/对端行为核实前一律按"能力缺失"处理
 *             （禁用对应扩展诊断，不算诊断错误）。
 *
 *             新板卡移植：复制本文件为 board_<name>_conf.c，按原理图改表即可。
 **************************************************************************************************/

#include <stddef.h>

#include "diaglib/diag_board_conf.h"

/* ---- 外设通道/写许可 ---- */
static const diag_periph_conf_t s_periphs[] = {
    /* UART0=调试口（P09 上拉引出），UART3=面板/连接器 [8][9] */
    { "uart",  (1u << 0) | (1u << 3), 1u },
    /* SPI0=板载 NOR GD25Q127（P15，业务在用）；SPI1=显示板；SPI2=看门狗口；SPI3=下载口。
       控制器寄存器被业务驱动持有，BOOT 不做写型自检；
       芯片层 spi 表已补 CYCLE_READ（SPCR/SPER/SFC 三项/TIMER0~2），故 RUN 保留只读基线比对 */
    { "spi",   (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3), 0u },
    /* I2C0/1 经电平转换引出到连接器（P09 MCU_SYN_*） */
    { "i2c",   (1u << 0) | (1u << 1), 1u },
    /* CAN0/CAN1 引出（P15） */
    { "can",   (1u << 0) | (1u << 1), 1u },
    /* GMAC0/1 RGMII 引出到连接器，板上无 PHY（P13） */
    { "gmac",  (1u << 0) | (1u << 1), 1u },
    /* PWM0~3 与 GPIO20~23 复用，串阻 33R/NC 默认不贴，且 GPIO22/23 网络用于
       PCIe 复位方向（P10/P14）：整组禁用，待硬件确认贴装后再放开 */
    { "pwm",   0x00000000u, 0u },
    /* SDIO1 与 NAND 复用引出（P09），装配介质 [待确认]：先只读 */
    { "sdio",  (1u << 0), 0u },
    { "emmc",  (1u << 0), 0u },
    { "hpet",  (1u << 0), 1u },
    /* GPIO0~3 与 FPGA 直连（P18 B14~B17），业务/引导相关：BOOT 禁写 */
    { "node_gpio",        (1u << 0), 0u },
    { "southbridge_gpio", (1u << 0), 1u },
};

/* ---- CPU 时钟环回：板上无 PWM 环回走线，暂缺。
       若硬件按《可诊断性设计规范》补线，取消注释并填实际通道 ----
   static const diag_pwm_loop_conf_t s_pwm_loop = {
       .master_ch = 0, .slave_ch = 1, .freq_hz = 1000000u, .tol_ppm = 200u,
   }; */

/* ---- SPI NOR：U82 GD25Q127（16MB，P15）。
       诊断扇区必须落在参数区（USER_PARA）与固件镜像之外 [待确认分区表]；
       驱动钩子对接应用层 flash 驱动（erase/write/read 为阻塞忙等，上电阶段调用），
       在钩子接好前保持 NULL，该项自动禁用 ----
   static const diag_spiflash_conf_t s_spi_nor = {
       .bus_ch = 0, .cs = 0, .diag_base = 0x00F00000u, .diag_len = 4096u,
       .erase = board_nor_erase, .write = board_nor_write, .read = board_nor_read,
       .delay_ms = board_nor_delay_ms,
   }; */

/* ---- DDR ECC：P12 画出 ECC 位颗粒组（U67）。
       [待确认] 装配状态与 bootloader x72 训练；确认前 present=0 ---- */
static const diag_ecc_conf_t s_ecc = {
    .present  = 0, /* TODO: 装配表确认后改 1 */
    .cnt_base = 0, /* 0 = 用 LS2K1500 芯片层默认寄存器基址 */
};

/* ---- GMAC 通信：无 PHY，验收口径=内部回环 ---- */
static const diag_gmac_comm_conf_t s_gmac_comm = {
    .mode     = DIAG_GMAC_INTERNAL_LB,
    .ch       = 0,
    .phy_addr = DIAG_BOARD_NO_CH,
};

/* ---- UART 通信：调试口 BOOT 内部环回；面板口只读监控业务流量 ---- */
static const diag_uart_comm_conf_t s_uart_comms[] = {
    { 0, DIAG_UART_INTERNAL_LB   },
    { 3, DIAG_UART_TRAFFIC_WATCH },
};

/* ---- I2C 从设备：板上无本地 EEPROM/RTC，对端模块清单 [待业主提供] ---- */
/* static const diag_i2c_slave_t s_i2c_slaves[] = { ... }; */

/* ---- GPIO 直连对：GPIO0~3↔FPGA 为单向引导/控制用途，
       不构成"输出翻转→输入采样"闭环 [待 FPGA 侧行为约定] ---- */
/* static const diag_gpio_pair_t s_gpio_pairs[] = { ... }; */

/* ---- HPET 精度比对：HPET 主计数器 vs CSYSRTC，只读，无需恢复 HPET 驱动 ---- */
static const diag_hpet_cmp_conf_t s_hpet_cmp = {
    .tol_ppm   = 50u,
    .window_us = 1000u,
};

const diag_board_conf_t g_diag_board_mcc201 = {
    .size          = sizeof(diag_board_conf_t),
    .version       = DIAG_BOARD_CONF_VERSION,

    .periphs       = s_periphs,
    .periph_cnt    = sizeof(s_periphs) / sizeof(s_periphs[ 0 ]),

    .pwm_loop      = NULL, /* 无环回走线 */
    .spi_nor       = NULL, /* 钩子待接 flash 驱动 */
    .ecc           = &s_ecc,
    .gmac_comm     = &s_gmac_comm,
    .uart_comms    = s_uart_comms,
    .uart_comm_cnt = sizeof(s_uart_comms) / sizeof(s_uart_comms[ 0 ]),
    .i2c_slaves    = NULL,
    .i2c_cnt       = 0,
    .gpio_pairs    = NULL,
    .gpio_cnt      = 0,
    .hpet_cmp      = &s_hpet_cmp,
    .sdio_media    = DIAG_SDIO_NONE, /* 装配介质待确认 */
};
