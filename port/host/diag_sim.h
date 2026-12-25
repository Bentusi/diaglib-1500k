#ifndef __DIAG_SIM_H__
#define __DIAG_SIM_H__

/**************************************************************************************************
 * Filename:   diag_sim.h
 * Purpose:    主机模拟端口对外接口（仅 DIAG_HOST_SIM 构建可见）。
 **************************************************************************************************/

#include <stdint.h>
#include <stdarg.h>
#include "diaglib/diag_config.h"
#include "diaglib/diag_io.h"

/*
 * 主机模拟端口（仅主机测试/应用使用）：用内存单元模拟寄存器与 RAM，
 * 用回调模拟功能外设的数据通路，并记录读写次数用于验证“运行期零写”。
 * 所有 diag_sim_* 接口都只在 DIAG_HOST_SIM 构建中有效，板端不会链接。
 */
/* 用库里的寄存器描述表建立"完美硬件"（必须在 diag_init 之前调用） */
void diag_sim_seed(void);

/* 访问统计：reads/writes 为全程累计，run_* 只统计进入运行阶段后的访问，用来证明只读约束 */
uint64_t diag_sim_reads(void);
uint64_t diag_sim_writes(void);
uint64_t diag_sim_run_reads(void);
uint64_t diag_sim_run_writes(void); /* 运行阶段落到硬件的写次数：期望恒为 0 */
void     diag_sim_clear_run_counters(void);

/* 读写任意模拟单元：force 用于制造“寄存器被外部改写”的故障，val 用于确认恢复后的值 */
void     diag_sim_force(uint64_t addr, uint64_t val); /* 模拟寄存器被外部扰动 */
uint64_t diag_sim_val(uint64_t addr);

/* =================================================================================================
 * 行为模型挂载：把"寄存器语义"升级为"数据通路"
 *
 * 扁平单元模型只能回答"这个地址里存着什么"，回答不了"发一个字节会不会真的回到接收缓冲"。
 * 因此给指定地址挂一对回调（rd/wr），访问命中时由模型给出物理响应；模型内部再经
 * diag_sim_cell_read / diag_sim_cell_write_raw 读写同一份单元存储，所以寄存器级诊断的
 * 初值/可写位语义仍由芯片层表决定，模型只负责动态行为（计数、移位、DMA、ACK/NAK、位翻转）。
 *
 * 未挂模型的地址按原语义处理：表里种子过的按 writable 生效，没种子过的只读。
 * 只有用 diag_sim_ram() 显式声明为 RAM 的区间才默认可写——描述符环与报文缓冲属于这一类，
 * 这样"把 DMA 缓冲当成寄存器去戳"的错误用法依然会被模型暴露出来。
 * ================================================================================================= */

typedef uint64_t (*diag_sim_rd_fn)(uint64_t addr, uint32_t width, void *ctx);
typedef void (*diag_sim_wr_fn)(uint64_t addr, uint32_t width, uint64_t val, void *ctx);

/* 给单个寄存器地址挂行为模型（任一回调可为 NULL，表示该方向仍走单元存储） */
void diag_sim_attach(uint64_t addr, diag_sim_rd_fn rd, diag_sim_wr_fn wr, void *ctx);

/* 声明一段区间为 RAM（可反复读写），用于 DMA 描述符环与报文缓冲 */
void diag_sim_ram(uint64_t base, uint32_t size);

/* 模型内部读写单元存储：cell_write_raw 绕过行为回调，避免"模型写自己又触发模型" */
uint64_t diag_sim_cell_read(uint64_t addr, uint32_t width);
void     diag_sim_cell_write_raw(uint64_t addr, uint32_t width, uint64_t val);

/* 模拟时基（模型据此做懒计算：计数器、门控、移位延迟都按虚拟时间推进） */
uint64_t diag_sim_now(void);

/* ---- 故障注入：每项功能诊断都要能被"制造出故障"证明它会报 ---- */
#define SIM_FAULT_PWM_DRIFT     (0x0001u) /* PWM 输出频率偏离预计 10% */
#define SIM_FAULT_UART_NORX     (0x0002u) /* UART 环回：发出去的数据不回来 */
#define SIM_FAULT_UART_FRAME    (0x0004u) /* UART 环回：回来但带帧错误 */
#define SIM_FAULT_I2C_NAK       (0x0008u) /* I2C：从设备不应答 */
#define SIM_FAULT_I2C_CORRUPT   (0x0010u) /* I2C：应答但回读数据错 */
#define SIM_FAULT_GPIO_STUCK    (0x0020u) /* GPIO：输入恒为 0（驱动器坏/未贴） */
#define SIM_FAULT_GMAC_DROP     (0x0040u) /* GMAC：发送描述符不被硬件回收 */
#define SIM_FAULT_GMAC_CORRUPT  (0x0080u) /* GMAC：收回到但内容被改写 */
#define SIM_FAULT_HPET_STOP     (0x0100u) /* HPET：主计数器停走 */
#define SIM_FAULT_ECC_CE        (0x0200u) /* DDR ECC：可纠错错误持续增长 */
#define SIM_FAULT_ECC_UE        (0x0400u) /* DDR ECC：出现不可纠错错误 */
#define SIM_FAULT_MEDIA_CORRUPT (0x0800u) /* SDIO/eMMC：回读数据位翻转 */
#define SIM_FAULT_NOR_CORRUPT   (0x1000u) /* SPI NOR：回读数据位翻转 */
#define SIM_FAULT_NOR_STUCK     (0x2000u) /* SPI NOR：擦除后仍有 0 位 */

/* 故障注入开关：bit 取 SIM_FAULT_* 之一，on=1 打开、0 关闭，fault_all 一次全开/全关 */
void     diag_sim_fault(uint32_t bit, int on);
uint32_t diag_sim_faulted(void);
void     diag_sim_fault_all(int on);

/* 按板级配置挂上所有需要行为模型的通路（在 diag_sim_seed() 之后、diag_init() 之前调用）。
   同时对"模型确实仿真到了"的 UNCONFIRMED 寄存器调用 diag_reg_confirm() 认领。 */
void diag_sim_wire_board(const diag_board_conf_t *board);

/* ---- 介质/flash 驱动钩子的仿真实现（真实目标机由板级工程提供同名签名的函数）---- */
int  sim_nor_erase(uint32_t addr);
int  sim_nor_write(uint32_t addr, const uint8_t *buf, uint32_t len);
int  sim_nor_read(uint32_t addr, uint8_t *buf, uint32_t len);
void sim_nor_delay_ms(uint32_t ms);
void sim_nor_reset(void);

int  sim_media_write(uint32_t blk, const uint8_t *buf, uint32_t len);
int  sim_media_read(uint32_t blk, uint8_t *buf, uint32_t len);
void sim_media_delay_ms(uint32_t ms);
void sim_media_reset(void);

/* 主机模拟里 DDR ECC 计数段的基址（芯片层未确认，板级配置需显式给出） */
#define DIAG_SIM_DDR_ECC_BASE (TO_UNCAC(0x21000000ULL))

/* 供 diag_port_t 使用的回调（delay_us 是功能级诊断的前提，缺失时相关项自动禁用） */
/* 供 diag_port_t 使用的回调：now_us 单调递增，crit_* 维护嵌套深度，delay_us 推进虚拟时间 */
uint64_t       diag_port_now_us(void);
diag_irq_flags_t diag_port_crit_enter(void);
void           diag_port_crit_exit(diag_irq_flags_t flags);
void           diag_port_log(const char *fmt, va_list ap);
void           diag_port_delay_us(uint32_t us);
int            diag_port_crit_depth(void);
void           diag_sim_burn_us(uint32_t us); /* 让纯 CPU 诊断项也消耗模拟时间 */

#endif /* __DIAG_SIM_H__ */
