#ifndef __DIAG_API_H__
#define __DIAG_API_H__

/**************************************************************************************************
 * Filename:   diag_api.h
 * Purpose:    diaglib-1500k 对外唯一接口。
 *             两种用法：
 *               1) 上电初始化阶段：diag_boot_diag() 一次性跑完全部诊断项（允许破坏性/需恢复项）
 *               2) 运行阶段：周期钩子里调用 diag_run_step()，按时间片推进分步诊断
 *
 *             运行阶段的硬约束（库内部强制，不依赖调用方）：
 *               - 只读：不对任何外设寄存器执行写操作，不做复位/模式切换/时钟或中断重配；
 *                 含写操作的诊断项（读写模板、CAN 切扩展模式、UART 置 DLAB 等）只在
 *                 DIAG_PHASE_BOOT 执行；
 *               - 有界：单次 diag_run_step() 的占用时间不超过配置窗口，避免主控周期超时；
 *               - 独占：仅访问 port 中声明的诊断工作区，不触碰业务内存。
 **************************************************************************************************/

#include <stdint.h>
#include "diag_port.h"
#include "diag_board_conf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 诊断阶段 */
typedef enum
{
    DIAG_PHASE_BOOT = 0, /* 上电初始化阶段：全量诊断，允许需恢复的写操作 */
    DIAG_PHASE_RUN  = 1, /* 运行阶段：只读、分片 */
} diag_phase_t;

/* 诊断分组（用于 diag_config_t.group_mask 勾选运行期参与范围） */
#define DIAG_GRP_KERNEL   (0x00000001u) /* CPU 通用寄存器 */
#define DIAG_GRP_INST     (0x00000002u) /* CPU 指令集（按指令类逐项分片） */
#define DIAG_GRP_CONF_REG (0x00000004u) /* 芯片配置寄存器（只读比对基线） */
#define DIAG_GRP_INT_REG  (0x00000008u) /* 中断控制器/IO 中断寄存器 */
#define DIAG_GRP_BUS_REG  (0x00000010u) /* DMA / 交叉开关 / PCIe 寄存器 */
#define DIAG_GRP_IF_REG   (0x00000020u) /* UART/SPI/I2C/CAN/PWM/GMAC/GPIO/HPET/SDIO/eMMC/CRP */
#define DIAG_GRP_RAM      (0x00000040u) /* RAM 分区扫描（备份-测试-恢复） */
#define DIAG_GRP_ROM      (0x00000080u) /* 常量区 CRC 扫描 */
#define DIAG_GRP_ALL      (0x000000FFu)

/* 时间片类别：说明该片被允许做哪类访问，供调度器与审计使用 */
typedef enum
{
    DIAG_SL_READONLY = 0, /* 只读比对，运行期允许 */
    DIAG_SL_RAM_RW   = 1, /* 只读写诊断工作区（独占内存），运行期允许 */
    DIAG_SL_CRC      = 2, /* 只读计算，运行期允许 */
    DIAG_SL_DEV_WR   = 3, /* 写外设寄存器（含恢复），仅上电阶段允许 */
} diag_slice_kind_t;

/* 诊断项静态描述（sample 与清单工具据此核对覆盖范围，init 之后即为最终值） */
typedef struct
{
    const char *name;     /* 时间片名，如 "uart3" / "inst7" / "ram" */
    uint32_t    group;    /* 所属 DIAG_GRP_* */
    uint8_t     kind;     /* diag_slice_kind_t */
    uint8_t     boot_only;/* 1=含外设写或一次性动作，仅上电阶段执行 */
    uint8_t     in_run;   /* 1=参与运行期时间片序列 */
    uint8_t     in_boot;  /* 1=参与上电全诊断（板级 boot_write=0 的业务占用组为 0） */
    uint32_t    est_us;   /* 标称单片耗时，用于时间片排布与超时预检 */
} diag_item_info_t;

/* 运行期配置 */
typedef struct
{
    uint32_t window_us;            /* 单次 diag_run_step() 允许占用的最大时间（0=用默认 1000us） */
    uint32_t ram_bytes_per_slice;  /* RAM 分片字节数（8 的倍数，<=1024，0=用默认 512） */
    uint32_t rom_bytes_per_slice;  /* 常量区分片字节数（8 的倍数，0=用默认 4096） */
    uint32_t group_mask;           /* 运行期参与的诊断分组，DIAG_GRP_* 或运算（0=用默认 DIAG_GRP_ALL） */
    uint8_t  stop_on_error;        /* 上电全诊断遇到首个错误即返回（1=停，0=跑完全部并累计） */
    /* 板级配置（NULL=不裁剪，行为与旧版一致）。静态数据，库只保存指针不拷贝。 */
    const diag_board_conf_t *board;
} diag_config_t;

/* 运行期进度快照 */
typedef struct
{
    uint8_t  inited;         /* 是否已 diag_init */
    uint8_t  round_done;     /* 最近一次 diag_run_step 是否刚好收尾一整轮 */
    uint16_t slice_pos;      /* 运行序列游标（本轮已执行的时间片个数） */
    uint16_t slice_total;    /* 运行序列长度 = 本轮时间片总数 */
    uint32_t rounds;         /* 已完成轮数 */
    uint32_t errors;         /* 累计错误次数 */
    int      last_err;       /* 最近一次错误码（0=无错误） */
    char     last_item[40];  /* 最近一次执行的诊断项名 */
    uint64_t last_span_us;   /* 最近一次 diag_run_step 实测占用 */
    uint64_t max_span_us;    /* 运行窗口历史最大占用，用于核对不超过 window_us */
    uint64_t overrun;        /* 运行窗口超出时间窗的次数（应恒为 0） */
    uint64_t boot_span_us;   /* 上电全诊断总耗时，与运行窗口分开计账 */
    uint32_t est_total_us;   /* 本轮时间片标称耗时合计（初值），上板后可对照 max_span_us 校准 */
} diag_run_stat_t;

/* 单个诊断项的累计结果 */
typedef struct
{
    const char *name;
    uint32_t    runs;     /* 已执行次数 */
    uint32_t    errors;   /* 出错次数 */
    int         last_err; /* 最近一次错误码 */
    uint64_t    max_us;   /* 历史最长单次耗时 */
} diag_item_stat_t;

/* ---- 生命周期 ---- */

/*
 * 装载诊断库。必须在任何诊断调用前执行一次。
 * 返回 0 成功；负值为参数错误（不进入诊断阶段）。
 */
int diag_init(const diag_port_t *port, const diag_config_t *cfg);

/* 当前阶段（未初始化时为 DIAG_PHASE_BOOT） */
diag_phase_t diag_phase(void);

/* ---- 上电全诊断 ---- */

/*
 * 一次性执行全部上电诊断项：通用寄存器、全部指令类、配置寄存器、
 * 全部外设寄存器的初值/读写/只读诊断、RAM 全区扫描、常量区基线 CRC。
 * 内部按项轮转，遇错时按 stop_on_error 决定是否继续。
 * 返回 0 表示全部通过，非 0 为第一个（或最后一个，取决于 stop_on_error）错误码。
 * 注意：本函数耗时以百 ms 计，只允许在业务启动前调用。
 */
int diag_boot_diag(void);

/* ---- 运行期分步诊断 ---- */

/*
 * 推进运行诊断：在 window_us 时间窗内连续执行若干个时间片，时间窗用尽立即返回。
 * 每个主控周期在空闲钩子里调用一次即可，一轮 = 全部 RUN 时间片走完一遍。
 * 返回 0 正常；非 0 为该片错误码（错误不中止后续轮次，仅计数）。
 */
int diag_run_step(void);

/* ---- 查询 ---- */

void diag_run_status(diag_run_stat_t *st);

/* 读取诊断项累计统计；max 为 out 数组容量，*count 返回实际填充个数 */
int diag_item_stats(diag_item_stat_t *out, int max, int *count);

/* 按下标取单项统计（下标与 diag_item_table 一致），适合维护任务里逐项输出 */
int diag_item_stat_at(uint32_t idx, diag_item_stat_t *out);

/* 诊断项静态表（供 sample 与清单工具核对，diag_init 之后内容才最终确定） */
const diag_item_info_t *diag_item_table(uint32_t *n);

/* ---- 板级能力协商 ---- */

/* 当前绑定的板级配置（未绑定返回 NULL） */
const diag_board_conf_t *diag_board(void);

/* 板级配置推导出的能力位：
   present = 板上具备、对应扩展诊断项已具备开工前提；
   absent  = 板上缺失/未确认（禁用，不算诊断错误）。
   未绑定板级配置时两者均为 0（未知，而非缺失）。 */
int diag_board_features(uint32_t *present, uint32_t *absent);

/* 错误码 -> 可读描述 */
const char *diag_strerror(int err);

/* 版本串 */
const char *diag_version(void);

/* ---- 只读约束的可观测性 ---- */

/* 运行阶段被写门禁拦截的外设写次数。期望恒为 0；非 0 说明寄存器表把运行期不该写的
   项标成了写类型，属于库的使用/配置错误，必须修表而不是忽略。 */
uint64_t diag_write_blocked_count(void);

/* 上电阶段实际发生的外设写次数。用于回归比对（改表后写次数变化即可发现覆盖面变化）。 */
uint64_t diag_write_issued_count(void);

#ifdef __cplusplus
}
#endif

#endif /* __DIAG_API_H__ */
