/**************************************************************************************************
 * Filename:   board_template_conf.c
 * Purpose:    板级配置空模板：复制本文件，按原理图逐项填写。
 *             每一项的"缺省=禁用"语义见 diag_config.h 第 3 段。
 *             用法：diag_config_t.board = &g_diag_board_myboard; 然后 diag_init()。
 * 合同需求:   对硬件设计的要求集中在此：R1.2/R4.1/R4.2/R5.2/R6.2/R7.3/R8.3/R9.2/R10.2/R11.2/R12.2 的板级前提与参数模板
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include <stddef.h>

#include "diaglib/diag_config.h"

/* 需要裁剪/限制的外设组。未列出的组 = 全通道可用 + BOOT 允许写型自检。 */
static const diag_periph_conf_t s_periphs[] = {
    /* { "uart", (1u<<0)|(1u<<3), 1u }, */
};

const diag_board_conf_t g_diag_board_template = {
    .size          = sizeof(diag_board_conf_t),
    .version       = DIAG_BOARD_CONF_VERSION,

    .periphs       = s_periphs, /* 无裁剪也可填 NULL */
    .periph_cnt    = sizeof(s_periphs) / sizeof(s_periphs[ 0 ]),

    .pwm_loop      = NULL, /* 有 PWM 输出→输入直连时填写 */
    .spi_nor       = NULL, /* 外挂 NOR 且驱动钩子就绪时填写 */
    .ecc           = NULL, /* ECC 颗粒实贴且 bootloader 使能后填写 */
    .gmac_comm     = NULL,
    .uart_comms    = NULL,
    .uart_comm_cnt = 0,
    .i2c_slaves    = NULL, /* 有确定的从设备+探测寄存器时填写 */
    .i2c_cnt       = 0,
    .gpio_pairs    = NULL, /* 有 GPIO 直连对（含 FPGA 配合约定）时填写 */
    .gpio_cnt      = 0,
    .hpet_cmp      = NULL, /* 需要 HPET vs CSYSRTC 精度比对时填写 */
    .sdio_media    = NULL, /* 板上有可插拔 SD 卡/EMMC 且介质驱动钩子就绪时填写 */
    .emmc_media    = NULL,
};
