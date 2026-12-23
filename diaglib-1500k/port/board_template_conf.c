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

/*
 * 外设裁剪表：每行三列分别是“组名、通道位图、BOOT 阶段是否允许写型自检”。
 * 未列出的组按“全通道可用 + 允许 BOOT 写”处理；一旦某外设被业务驱动占用，必须
 * 在这里把写许可设为 0，运行期仍然可以只读比对带 CYCLE_READ 的寄存器。
 * 下面这行是示例：只保留 uart 的通道 0 和通道 3，并允许 BOOT 写型自检；
 * 实际板卡请按原理图逐组填写，不要保留不存在的通道。
 */
static const diag_periph_conf_t s_periphs[] = {
    /* { "uart", (1u<<0)|(1u<<3), 1u }, */
};

const diag_board_conf_t g_diag_board_template = {
    .size          = sizeof(diag_board_conf_t),
    .version       = DIAG_BOARD_CONF_VERSION,

    .periphs       = s_periphs, /* 无裁剪也可填 NULL */
    .periph_cnt    = sizeof(s_periphs) / sizeof(s_periphs[ 0 ]),

    /*
     * 以下功能项全部为空表示“硬件前提未提供”，对应诊断自动禁用而不是报错。
     * 只有原理图确认外部连线/介质/从设备存在，并且驱动钩子（读写/延时回调）准备好时
     * 才填写对应指针；填错参数会在 diag_init 或功能项参数检查阶段返回 *_PARA。
     */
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
