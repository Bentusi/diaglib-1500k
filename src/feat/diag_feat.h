/**************************************************************************************************
 * Filename:   diag_feat.h
 * Purpose:    本文件对应的合同需求条目如下（其余说明见各函数注释）。
 * 合同需求:   功能级需求项（R1.x/R4.x/R5.2/R6.2/R7.3/R8.x/R9.2/R10.2/R11.2/R12.2）的统一注册方式：
 *             每项提供 ready/exec/reset 三个回调，由调度器按前提是否具备决定建不建时间片
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#ifndef __DIAG_FEAT_H__
#define __DIAG_FEAT_H__

/**************************************************************************************************
 * Filename:   diag_feat.h
 * Purpose:    功能级诊断（回环 / 读写 / 定时精度）的统一入口声明。
 *             需求关联：交付-1/交付-2 要求外设不仅“寄存器能读写”，还要“真实数据
 *             能走通”。寄存器级诊断只能证明控制器配置值正确；功能级诊断通过实际
 *             发波、收字节、读写存储介质、比对时基等方式，验证从控制器到引脚/存储
 *             的整条通路，对应 R1.1/R1.2/R4.1/R4.2/R5.2/R6.2/R7.2/R7.3/R8.2/R8.3/
 *             R9.2/R10.2/R11.2/R12.2。
 *
 *             设计思路（为什么不把外设名写死在调度器里）：
 *             调度器只认 diag_feat_t 和 diag_feat_list()，不认识任何具体外设：
 *             新增一项功能诊断 = 在 src/feat/ 下加一个文件、在注册表里加一行，
 *             diag_sched.c 与总体配置都不用动。具体外设的寄存器地址与位定义仍放在
 *             src/periph/ 的表里，功能代码只按名字取寄存器，换芯片时不必改功能实现。
 *
 *             每个功能项自己声明硬件前提，避免把“板上没接这项硬件”误报成“硬件故障”：
 *               ready() 返回 0 = “这块板/这份配置不具备该诊断的前提”，调度器不建时间片，
 *                     diag_board_features() 把它记为 absent（缺失，不产生诊断错误码）；
 *               exec()  在临界区内被调用，phase 由调度器给定。上电阶段允许写外设/介质，
 *                     运行阶段任何对外设的写都会被 diag_io.h 的写保护拦下并计数；
 *                     所以只有纯只读的功能项（DDR ECC 计数、UART 流量监控、HPET 时基比对）
 *                     标 run_ok=1，其余项只在 BOOT 阶段执行；
 *               reset() 复位跨次数比较用的内部状态（如上一次计数值），防止重复上电或
 *                     重复 diag_init 后拿上一轮的旧值做差，误报与硬件无关的偏差。
 *
 *             与 port/ 的约定：主机模拟用 port/host/diag_sim.h 的 diag_sim_attach() 给某个地址区间
 *             挂“行为模型”，让回环真的把数据走一圈。功能项代码不感知模型存在——
 *             它只按寄存器定义的读写规则操作，模型负责给出物理响应（含故障注入下的错误响应）。
 *             这保证同一份功能诊断代码既能在板端驱动真实硬件，也能在主机上被测试。
 **************************************************************************************************/

#include <stdint.h>
#include "diaglib/diag_api.h"
#include "diaglib/diag_config.h"

/* 一个功能级诊断项 */
typedef struct
{
    const char *name;     /* 时间片名，出现在 diag_item_table 与故障日志里 */
    uint32_t    feat_bit; /* 对应 DIAG_FEAT_*（决定建不建片、算 present 还是 absent） */
    uint32_t    grp_bit;  /* 所属诊断分组 DIAG_GRP_*，受 cfg.group_mask 裁剪 */
    uint8_t     kind;     /* diag_slice_kind_t */
    uint8_t     run_ok;   /* 1=RUN 阶段也执行（纯只读）；0=仅 BOOT */
    uint32_t    est_us;   /* 预计单片耗时，上板后由实测 max_us 覆盖 */

    int (*ready)(void);                                /* 前提是否具备 */
    int (*exec)(uint64_t arg, diag_phase_t phase);     /* 执行 */
    /* 滚动基准复位（可 NULL）：diag_boot_diag() 在建链后、跑第一片之前统一调用。
       带跨次比较状态的功能项（HPET 时基比对、ECC 计数增量）必须提供，
       否则重复上电/重新 init 会拿上一轮的旧采样做差，报出与硬件无关的偏差。 */
    void (*reset)(void);
} diag_feat_t;

const diag_feat_t *diag_feat_list(uint32_t *count);

/* ---- 各项 ready/exec（一个功能一个文件）---- */

int diag_feat_pwm_ready(void);
int diag_feat_pwm_exec(uint64_t arg, diag_phase_t phase);

int diag_feat_uart_ready(void);
int diag_feat_uart_exec(uint64_t arg, diag_phase_t phase);
void diag_feat_uart_reset(void); /* 清 RUN 阶段累计的线路错误观测 */

int diag_feat_i2c_ready(void);
int diag_feat_i2c_exec(uint64_t arg, diag_phase_t phase);

int diag_feat_gmac_ready(void);
int diag_feat_gmac_exec(uint64_t arg, diag_phase_t phase);

int diag_feat_gpio_ready(void);
int diag_feat_gpio_exec(uint64_t arg, diag_phase_t phase);

int diag_feat_spim_ready(void);
int diag_feat_spim_exec(uint64_t arg, diag_phase_t phase);

int diag_feat_sdio_ready(void);
int diag_feat_sdio_exec(uint64_t arg, diag_phase_t phase);

int diag_feat_emmc_ready(void);
int diag_feat_emmc_exec(uint64_t arg, diag_phase_t phase);

int diag_feat_hpet_ready(void);
int diag_feat_hpet_exec(uint64_t arg, diag_phase_t phase);

int diag_feat_ecc_ready(void);
int diag_feat_ecc_exec(uint64_t arg, diag_phase_t phase);

/* ---- 主机自检用的观测点（不参与目标机接口，只在演示/验收里核对）----
   这些接口把功能项最近一次运行得到的中间量暴露给测试代码，便于断言“数据确实走了
   一圈”而不只看返回值；目标机业务代码不需要调用它们。 */

uint64_t diag_feat_pwm_counts(void);  /* 最近一次环回实测到的边沿计数 */
uint32_t diag_feat_uart_lsr_errors(void); /* RUN 阶段累计到的线路错误位 */
uint32_t diag_feat_i2c_probed(void);  /* 本次实际探测过的从设备个数 */
uint64_t diag_feat_hpet_ppm(void);    /* 最近一次 HPET 与时基的偏差（ppm） */
void     diag_feat_hpet_reset(void);  /* 复位滚动基准 */
uint32_t diag_feat_ecc_totals(uint32_t which); /* 1=CE 累计，其它=UE 累计 */
void     diag_feat_ecc_reset(void);

/* ---- 功能项共用的移植层工具（src/feat/diag_feat_util.c）---- */

/* 移植层是否提供忙等延时：BOOT 阶段的门控/超时都依赖它 */
int diag_feat_can_wait(void);

/* 等待 us 微秒；无 delay_us 回调时返回 -1，调用方据此判定该项不可执行 */
int diag_feat_wait_us(uint32_t us);

/* 一次带延时的轮询：每轮调用 read_fn，命中条件为 (值 & mask) == want，超时返回 0。
   要"等某位为 0"就传 mask=该位、want=0。read_fn 由调用方给出，
   保持各功能项自己的寄存器语义在本文件之外。 */
typedef uint64_t (*diag_feat_poll_fn)(void *ctx);
int diag_feat_poll(diag_feat_poll_fn read_fn, void *ctx, uint64_t mask, uint64_t want, uint32_t tries,
                   uint32_t step_us);

#endif /* __DIAG_FEAT_H__ */
