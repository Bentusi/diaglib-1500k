/**************************************************************************************************
 * Filename:   peripheral_reg.h
 * Purpose:    本文件对应的合同需求条目如下（其余说明见各函数注释）。
 * 合同需求:   R2.1 / R2.2 / R2.3：寄存器描述表结构与标志（INIT_VALUE/READ_WRITE/CYCLE_READ/READ_ONLY/KEEP_RO/UNCONFIRMED）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#ifndef __PERIPHERAL_REG_H__
#define __PERIPHERAL_REG_H__

/**************************************************************************************************
 * Filename:   peripheral_reg.h
 * Purpose:    LS2K1500 外设寄存器描述表与寄存器级诊断。
 *             诊断方式（need_diag 位）：
 *               INIT_VALUE  读实测值与 defaultv 比对            —— 只读，BOOT/RUN 均可
 *               READ_WRITE  写 0x5555.../0xaaaa... 模板后回读   —— 写外设，仅 BOOT
 *               CYCLE_READ  与上次快照比对，值必须稳定          —— 只读，RUN 的主力
 *               READ_ONLY   写入模板值应被硬件忽略              —— 写外设，仅 BOOT
 **************************************************************************************************/

#include <stdint.h>
#include "diag_api.h"

#define DIAG_TEMPLATE0 (0x5555555555555555ULL)
#define DIAG_TEMPLATE1 (0xaaaaaaaaaaaaaaaaULL)

#define NO_NEED_DIAG   (0x00)
#define INIT_VALUE     (0x01) /* 初值比对（只读） */
#define READ_WRITE     (0x02) /* 写模板回读（写外设） */
#define CYCLE_READ     (0x04) /* 周期基准比对（只读） */
#define READ_ONLY      (0x08) /* 只读位写入应无效（写外设） */

/* 该寄存器被业务占用，任何阶段都不得写入（READ_WRITE/READ_ONLY 位将被调度器忽略）。
   用于中断路由、时钟分频、PHY 校准等"写了就把业务打歪"的寄存器。 */
#define KEEP_RO        (0x10)

/* 偏移/位定义尚未与芯片手册核对（多为功能级诊断预留的表项）。
   带该位的表项：寄存器级诊断不读不写；按名字取地址的 diag_reg_addr() 返回 0，
   依赖它的功能诊断因此自动禁用——宁可少一项诊断，也不要拿猜的偏移去戳硬件。
   手册核对无误后，去掉表里的 UNCONFIRMED 即生效（主机模拟可用 diag_reg_confirm() 代为认领）。 */
#define UNCONFIRMED    (0x20)

#define NEED_INIT_VALUE_DIAG(reg) (((reg)->need_diag) & INIT_VALUE)
#define NEED_READ_WRITE_DIAG(reg) (((reg)->need_diag) & READ_WRITE)
#define NEED_CYCLE_READ_DIAG(reg) (((reg)->need_diag) & CYCLE_READ)
#define NEED_READ_ONLY_DIAG(reg)  (((reg)->need_diag) & READ_ONLY)
#define IS_KEEP_RO(reg)           (((reg)->need_diag) & KEEP_RO)
#define IS_UNCONFIRMED(reg)       (((reg)->need_diag) & UNCONFIRMED)

/* peripheral_diag 的返回位 */
#define ERR_TYPE_INIT_VALUE (0x01)
#define ERR_TYPE_READ_WRITE (0x02)
#define ERR_TYPE_CYCLE_READ (0x04)
#define ERR_TYPE_BIT_WIDTH  (0x08)
#define ERR_TYPE_READ_ONLY  (0x10)

typedef struct
{
    char     name[64];
    uint64_t defaultv;  /* 期望初值 */
    uint64_t addr;      /* 相对外设基址的偏移 */
    uint64_t mask;      /* 比较位 */
    uint32_t bitwidth;  /* 8/16/32/64，其它值判为表错误（ERR_TYPE_BIT_WIDTH） */
    uint32_t need_diag; /* INIT_VALUE|READ_WRITE|CYCLE_READ|READ_ONLY|KEEP_RO */
    uint64_t value;     /* 周期基准快照：采集时同步写入仅供单通道组调试查看；比对以 diag_reg_diag.c 的按地址槽表为准（多通道共用一张表时互不覆盖） */
} reg_t;

/* 一类外设（可按通道展开）的寄存器组 */
typedef struct
{
    const char *name;   /* 外设名，如 "uart" */
    uint64_t    channels; /* 通道数（无通道概念填 1） */
    uint64_t  (*base)(uint64_t channel); /* 通道 -> 已 TO_UNCAC 的基址 */
    reg_t      *regs;   /* 寄存器描述数组（基址为偏移） */
    uint32_t    reg_cnt;/* 数组元素个数 */
    const char *alt_of; /* 非 NULL：本组是某组的"模式切换视图"（同地址、靠模式位切换） */
    uint64_t    mode_off;  /* 选择该视图的控制寄存器偏移（相对基址） */
    uint64_t    mode_mask; /* 用于识别模式切换视图的位 */
    uint64_t    mode_val;  /* 命中该视图时模式位的取值 */
} diag_reg_group_t;

/* 枚举全部外设寄存器组，供调度器/清单工具/主机模型使用。
   组定义在 src/periph/ 下按"一个物理外设一个文件"排布，注册顺序见 src/diag_reg_groups.c。 */
const diag_reg_group_t *const *diag_reg_groups(uint32_t *count);

/* 按组名查寄存器组（找不到返回 NULL） */
const diag_reg_group_t *diag_reg_group_find(const char *group_name);

/*
 * 按"组名 + 寄存器名"查表项（找不到返回 NULL）。
 * 功能级诊断（src/feat/）只允许用名字取寄存器，不允许出现地址常量：
 * 换芯片时表在 src/periph/ 里换，功能代码不动；表里没有该寄存器 = 该芯片不具备
 * 这项能力，功能诊断自行禁用。
 * 仍标着 UNCONFIRMED 的表项按"没有"处理（见 diag_reg_confirm）。
 */
const reg_t *diag_reg_lookup(const char *group_name, const char *reg_name);

/* 手册核对无误后解除某表项的 UNCONFIRMED（主机模型也用它认领自己仿真的寄存器）。
   返回 0 表示该表项确实存在并已解除，-1 表示表里没有这个名字。 */
int diag_reg_confirm(const char *group_name, const char *reg_name);

/*
 * 取某通道某寄存器的绝对地址（找不到返回 0）。
 * width 返回访问宽度（字节），mask 返回比较位，二者可为 NULL。
 */
uint64_t diag_reg_addr(const char *group_name, uint64_t channel, const char *reg_name, uint32_t *width,
                       uint64_t *mask);

/* 通道基址是否有效（非法通道号返回 0） */
uint64_t diag_reg_group_base(const diag_reg_group_t *grp, uint64_t channel);

/*
 * 该外设组的寄存器表里是否存在 CYCLE_READ 项。
 * 调度器据此决定某个通道要不要排进运行期时间片：没有基准可比对的表，
 * 排进去只会白占时间（旧实现是 40 项全排，其中多数在周期模式下什么都不检查）。
 */
int diag_reg_group_has_cycle_read(const char *group_name);

/*
 * 寄存器级诊断。
 * phase = DIAG_PHASE_BOOT：执行 INIT_VALUE / READ_WRITE / READ_ONLY（写后必恢复原值）
 * phase = DIAG_PHASE_RUN ：只执行 CYCLE_READ 比对；表里的写类标志一律跳过。
 * 返回 ERR_TYPE_* 位组合。
 */
int peripheral_diag(uint64_t base_addr, reg_t *reg_set, uint32_t reg_cnt, diag_phase_t phase);

/* 抓取一组寄存器的周期基准（纯读），按寄存器地址存入槽表，并同步各项 reg->value */
int diag_reg_baseline_capture(uint64_t base_addr, reg_t *reg_set, uint32_t reg_cnt);

/* 抓取全部外设（含全部通道）的周期基准 */
int diag_reg_baseline_capture_all(void);

/* ---- 各外设寄存器诊断（phase 显式传入）---- */
int diag_dma_reg(uint64_t ch, diag_phase_t phase);
int diag_bridge_int_ctrl_reg(uint64_t ch, diag_phase_t phase);
int diag_node_io_int_reg(uint64_t ch, diag_phase_t phase);
int diag_ext_io_int_reg(uint64_t ch, diag_phase_t phase);
int diag_cross_switch_reg(uint64_t ch, diag_phase_t phase);
int diag_can_reg(uint64_t ch, diag_phase_t phase);
int diag_node_gpio_reg(uint64_t ch, diag_phase_t phase);
int diag_southbridge_gpio_reg(uint64_t ch, diag_phase_t phase);
int diag_crypto_reg(uint64_t ch, diag_phase_t phase);
int diag_pcie_conf_reg(uint64_t ch, diag_phase_t phase);
int diag_pcie_port_conf_reg(uint64_t ch, diag_phase_t phase);
int diag_spi_reg(uint64_t ch, diag_phase_t phase);
int diag_uart_reg(uint64_t ch, diag_phase_t phase);
int diag_sdio_reg(uint64_t ch, diag_phase_t phase);
int diag_emmc_reg(uint64_t ch, diag_phase_t phase);
int diag_hpet_reg(uint64_t ch, diag_phase_t phase);
int diag_i2c_reg(uint64_t ch, diag_phase_t phase);
int diag_pwm_reg(uint64_t ch, diag_phase_t phase);
int diag_gmac_reg(uint64_t ch, diag_phase_t phase);

/* DDR ECC 计数段的芯片层默认基址；返回 0 = 芯片层未确认，需板级 ecc->cnt_base 覆盖 */
uint64_t diag_ddr_ecc_base(void);

/* 兼容旧调用名（内部按当前阶段转发），便于原工程逐步切换 */
#define peripheral_reg_diag_all(phase) diag_reg_baseline_capture_all()

#endif /* __PERIPHERAL_REG_H__ */
