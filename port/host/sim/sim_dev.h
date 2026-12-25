#ifndef __SIM_DEV_H__
#define __SIM_DEV_H__

/**************************************************************************************************
 * Filename:   sim_dev.h
 * Purpose:    主机模拟的行为模型层（port/host/sim/）内部接口。
 *             每个 .c 是一个外设的"物理响应"模型：不实现寄存器语义（那由芯片层寄存器表 +
 *             扁平单元模型负责），只实现"数据真的走了一圈"所必需的那几个动态寄存器：
 *
 *               sim_uart  —— LSR 的 DR/错误位随发送延迟出现；DAT 写入经内部环回回到接收
 *               sim_pwm   —— cap_ctrl 起停计数窗、in_count 给出窗内实测上升沿数
 *               sim_i2c   —— CR 命令按 TX  fifo 驱动从设备 EEPROM，ACK/NACK 与回读由模型判定
 *               sim_gpio  —— 输入寄存器按板级"直连对"从对应输出寄存器的当前值取电平
 *               sim_gmac  —— 发送描述符被硬件收取后，把报文缓冲整段搬到接收缓冲（内部回环）
 *               sim_hpet  —— main_counter 按时基懒计算，可注入停表
 *               sim_memc  —— DDR ECC 计数寄存器，可注入 CE 增长 / UE 出现
 *               sim_media —— SPI NOR 与 SDIO/eMMC 的介质内容（数组建模，可注入位翻转）
 *
 *             挂载时机：diag_sim_seed() 之后、diag_init() 之前，由 diag_sim_wire_board() 统一调用，
 *             因为只有此时才知道板级配置里到底接了哪些通道、哪些诊断区。
 *
 *             约定：模型内部读写单元存储一律用 diag_sim_cell_read / diag_sim_cell_write_raw
 *             （见 diag_sim.h），不要用 readx/writex，否则会再次触发自己挂的回调。
 **************************************************************************************************/

#include <stdint.h>
#include "diaglib/diag_config.h"

/* 全部模型的内部状态复位（diag_sim_seed 里调用，保证每个用例从干净硬件开始） */
void sim_models_reset(void);

/* 各模型的挂载：按板级配置里实际存在的通道/资源挂，挂不上就不挂（该项在能力协商里为缺失） */
void sim_uart_attach(const diag_board_conf_t *board);
void sim_pwm_attach(const diag_board_conf_t *board);
void sim_i2c_attach(const diag_board_conf_t *board);
void sim_gpio_attach(const diag_board_conf_t *board);
void sim_gmac_attach(const diag_board_conf_t *board);
void sim_hpet_attach(const diag_board_conf_t *board);
void sim_memc_attach(const diag_board_conf_t *board);

/* 各模型的内部状态复位 */
void sim_uart_reset(void);
void sim_pwm_reset(void);
void sim_i2c_reset(void);
void sim_gpio_reset(void);
void sim_gmac_reset(void);
void sim_hpet_reset(void);
void sim_memc_reset(void);

/* 介质模型只需要复位数据，钩子函数由板级配置直接给出（sim_nor_* / sim_media_*） */
void sim_media_models_reset(void);

#endif /* __SIM_DEV_H__ */
