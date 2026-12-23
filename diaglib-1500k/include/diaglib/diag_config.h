/**************************************************************************************************
 * Filename:   diag_config.h
 * Purpose:    本文件对应的合同需求条目如下（其余说明见各函数注释）。
 * 合同需求:   全部功能级需求的“硬件设计前提”落点：R1.2/R4.1/R4.2/R5.2/R6.2/R7.3/R8.3/R9.2/R10.2/R11.2/R12.2 各对应一个板级结构体
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#ifndef __DIAG_CONFIG_H__
#define __DIAG_CONFIG_H__

/**************************************************************************************************
 * Filename:   diag_config.h
 * Purpose:    diaglib-1500k 的总体配置：一个文件说清"库要什么、怎么跑、这块板子上有什么"。
 *             分三段：
 *               1) 移植层 diag_port_t  —— 时钟/临界区/日志/诊断工作区，业务必须提供；
 *               2) 运行层 diag_config_t —— 时间窗、分片粒度、参与分组、遇错是否停止；
 *               3) 板级层 diag_board_conf_t —— 外设通道与写许可、各扩展诊断的硬件前提。
 *
 *             三层职责不重叠：芯片层（寄存器表/复位值）在 src/periph/ 随型号走，
 *             本文件不含任何寄存器地址；换板卡只改第 3 段，换操作系统只改第 1 段。
 *
 *             裸机约束：
 *               - 配置全部为编译期 const 静态数据，库只保存指针、不拷贝不修改（寄存器基准除外）；
 *               - 板级配置缺项 = 该项禁用，并在能力协商里记为"缺失"，缺失不算诊断错误；
 *               - 版本兼容：diag_board_conf_t 首字段 size = sizeof(diag_board_conf_t)，
 *                 新字段只追加在尾部，库按 size 判断调用方编译时用的结构版本。
 **************************************************************************************************/

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =================================================================================================
 * 1) 移植层：库对外部的全部依赖
 * ================================================================================================= */

/* 临界区令牌：目标机为状态寄存器值，模拟环境可为 0 */
typedef uintptr_t diag_irq_flags_t;

typedef struct
{
    /* ---- 必选 ---- */

    /* 单调微秒时钟，用于时间片耗时核算。返回 0 也必须单调不回退。 */
    uint64_t (*now_us)(void);

    /* 关全局中断/开全局中断。时间片内所有诊断项必须被一对 enter/exit 完整包裹，
       保证指令诊断的上下文不被打断，且 RAM 备份-改写-恢复期间不被其它执行流读到脏数据。 */
    diag_irq_flags_t (*crit_enter)(void);
    void (*crit_exit)(diag_irq_flags_t flags);

    /* ---- 必选（数据区）---- */

    /* RAM 诊断工作区：必须由诊断库独占（独立段，不与业务数据/栈/算法共享）。
       库只在该区间内做写-读-恢复，越界即为配置错误。 */
    uint64_t ram_base;
    uint32_t ram_len;

    /* ROM/常量区诊断范围：上电首轮算基准 CRC，之后只读并比对。 */
    uint64_t rom_base;
    uint32_t rom_len;

    /* ---- 可选（置 NULL 则对应能力自动关闭）---- */

    /* 忙等延时。仅上电阶段允许使用，运行期时间片内不得依赖它拉长占用时间。 */
    void (*delay_us)(uint32_t us);

    /* 日志输出，printf 风格的 vsnprintf 变体。可为 NULL（静默）。
       目标机把已有的 vprintk(fmt, ap) 接上即可；实现方需自行保证不阻塞，
       因为运行期时间片是在临界区里调用的。 */
    void (*log)(const char *fmt, va_list ap);
} diag_port_t;

/* =================================================================================================
 * 2) 运行层：周期与分片粒度
 * ================================================================================================= */

/* 板级结构的完整定义在第 3 段，此处先行声明供 diag_config_t 引用 */
typedef struct diag_board_conf_s diag_board_conf_t;

/* 诊断分组（用于 diag_config_t.group_mask 勾选运行期参与范围） */
#define DIAG_GRP_KERNEL   (0x00000001u) /* CPU 通用寄存器 */
#define DIAG_GRP_INST     (0x00000002u) /* CPU 指令集（按指令类逐项分片） */
#define DIAG_GRP_CONF_REG (0x00000004u) /* 芯片配置寄存器（只读比对基准） */
#define DIAG_GRP_INT_REG  (0x00000008u) /* 中断控制器/IO 中断寄存器 */
#define DIAG_GRP_BUS_REG  (0x00000010u) /* DMA / 交叉开关 / PCIe 寄存器 */
#define DIAG_GRP_IF_REG   (0x00000020u) /* UART/SPI/I2C/CAN/PWM/GMAC/GPIO/HPET/SDIO/eMMC/CRP 寄存器级 */
#define DIAG_GRP_RAM      (0x00000040u) /* RAM 分区扫描（备份-测试-恢复）+ DDR ECC 计数 */
#define DIAG_GRP_ROM      (0x00000080u) /* 常量区 CRC 扫描 */
#define DIAG_GRP_COMM     (0x00000100u) /* 通信/环回功能诊断：PWM 时钟环回、UART 环回与流量、I2C 从设备、GMAC 内部回环、GPIO 直连对 */
#define DIAG_GRP_MEDIA    (0x00000200u) /* 介质读写功能诊断：SPI NOR、SDIO/eMMC 诊断区 */
#define DIAG_GRP_TIME     (0x00000400u) /* 定时精度功能诊断：HPET 主计数器 vs 移植层时基 */
#define DIAG_GRP_ALL      (0x000007FFu)

/* 各缺省值：diag_config_t 对应字段填 0 即用缺省 */
#define DIAG_DEF_WINDOW_US       (1000u)
#define DIAG_DEF_RAM_SLICE_BYTES (512u)
#define DIAG_DEF_ROM_SLICE_BYTES (4096u)

typedef struct
{
    uint32_t window_us;            /* 单次 diag_run_step() 允许占用的最大时间（0=用默认 1000us） */
    uint32_t ram_bytes_per_slice;  /* RAM 分片字节数（8 的倍数，<=1024，0=用默认 512） */
    uint32_t rom_bytes_per_slice;  /* 常量区分片字节数（8 的倍数，0=用默认 4096） */
    uint32_t group_mask;           /* 运行期参与的诊断分组，DIAG_GRP_* 或运算（0=用默认 DIAG_GRP_ALL） */
    uint8_t  stop_on_error;        /* 上电全诊断遇到首个错误即返回（1=停，0=跑完全部并累计） */
    /* 板级配置（NULL=不裁剪，全通道 + BOOT 允许写型自检）。静态数据，库只保存指针不拷贝。 */
    const diag_board_conf_t *board;
} diag_config_t;

/* =================================================================================================
 * 3) 板级层：这块板子上接了什么、业务占用了什么
 *
 *    本层同时是"可诊断性硬件设计要求"的落点。每一项功能诊断都对硬件/系统提一条前提，
 *    前提不满足时该项自动禁用（记入 absent，不算诊断错误）：
 *
 *      PWM 时钟环回   —— 板上必须有 master PWM 输出到 slave PWM 输入的环回走线（或 0Ω 可选贴），
 *                        两通道不得被业务占用；slave 侧需具备输入计数能力。见 diag_pwm_loop_conf_t。
 *      SPI NOR 固件   —— 控制器与片选明确，且 flash 分区表里划出一段"诊断专用扇区"
 *                        （不得与参数区 USER_PARA / 固件镜像重叠）；驱动钩子为忙等、可在临界区内调用。
 *      DDR ECC        —— ECC 位颗粒已贴装且 bootloader 训练时使能 x72 连接方式，错误计数寄存器可读。
 *      GMAC 通信      —— 内部回环不需要 PHY，但必须提供一段 DMA 可达、非缓存（或在一致性窗口内）、
 *                        诊断独占的描述符环与报文缓冲区；外部链路则要求板上/背板有 PHY 或环回器。
 *      UART 通信      —— 环回模式要求该口在 BOOT 阶段未被业务持有（可安全改 LCR/MCR）；
 *                        流量监控模式要求该口在 RUN 阶段由业务正常使用，库只读 LSR/MSR。
 *      I2C 通信       —— 板上实际挂载的从设备清单（总线号、7-bit 地址、可读写探测寄存器、
 *                        写入模板与回读比较位）；探测会占用总线一次事务，要求 BOOT 阶段总线空闲。
 *      GPIO 直连对    —— 成对的 GPIO 直连（输出→输入），且两端方向可由诊断库配置；
 *                        单向/三态网络不构成闭环，不能作为直连对填入。
 *      HPET 定时精度  —— HPET 主计数器在诊断期间持续计数（复位后未被停表），
 *                        并给出其计数频率；与移植层 now_us 做滚动比对，库不写 HPET。
 *      SDIO/eMMC 介质 —— 介质已由业务驱动完成上电初始化，且有一段可反复读写的诊断保留区
 *                        （eMMC GP 分区 / SD 卡专用区域），避开文件系统元数据与固件区。
 *
 *    结构演进：首字段 size = sizeof(diag_board_conf_t)，新字段只追加在尾部；
 *    库按 size 判断调用方编译时的结构版本，版本不符直接 diag_init 失败。
 * ================================================================================================= */

#define DIAG_BOARD_CONF_VERSION (2u)
#define DIAG_BOARD_NO_CH        (0xFFu) /* 单字段内的"无通道"标记 */

/* ---- 外设通道与写许可协商 ----
   group 取 diag_reg_groups() 的组名（uart/spi/i2c/can/pwm/gmac/sdio/emmc/hpet/
   node_gpio/southbridge_gpio/dma/bridge_int_ctrl/node_io_int/ext_io_int/
   cross_switch/pcie_conf/pcie_port_conf/des/aes/emmc）。
   表中未列出的组 = 全通道可用 + BOOT 允许写（与无板级配置时行为一致）。 */
typedef struct
{
    const char *group;
    uint32_t    chan_mask; /* bit i=1：通道 i 板上存在且允许诊断；整组不用填 0 */
    uint8_t     boot_write;/* 1=上电阶段允许写型自检；0=业务占用，仅保留运行期只读比对 */
} diag_periph_conf_t;

/* ---- CPU 时钟环回：一路 PWM 输出方波，另一路接收比对 ----
   硬件前提：板上存在 master 输出到 slave 输入的直连（或 0Ω 可选贴），串阻实贴。
   诊断方法：master 按 src_clk_hz/div/period 输出预计频率，slave 在 gate_us 门控内做输入计数，
             实测计数与预计计数的偏差超过 tol_ppm 即判失败（等价于频偏超差）。 */
typedef struct
{
    uint8_t  master_ch; /* 输出方波的 PWM 通道 */
    uint8_t  slave_ch;  /* 环回接收的 PWM 通道 */
    uint32_t freq_hz;   /* 预计输出频率 */
    uint32_t tol_ppm;   /* 允许频偏（ppm） */
    uint32_t src_clk_hz;/* master PWM 的输入时钟（LS2K1500 南桥 PWM 通常为 100MHz，随板级时钟树确认） */
    uint32_t gate_us;   /* 单次计数门控时间，必须 <= 时间片预算（0=用默认 1000us） */
} diag_pwm_loop_conf_t;

#define DIAG_PWM_LOOP_DEF_GATE_US (1000u)

/* ---- SPI NOR（固件/ROM 读写诊断）----
   驱动钩子由板级工程提供（对接既有 flash 驱动），任一必需钩子为 NULL 则该项禁用。
   钩子在临界区内被调用，实现必须忙等、不得阻塞。 */
typedef struct
{
    uint8_t  bus_ch;    /* SPI 控制器通道号 */
    uint8_t  cs;        /* 片选 */
    uint32_t diag_base; /* 诊断专用扇区偏移（必须避开参数区/固件区） */
    uint32_t diag_len;  /* 诊断区长度 */
    uint32_t blk_len;   /* 擦除粒度（扇区大小，0=用默认 4096） */
    int      (*erase)(uint32_t addr);
    int      (*write)(uint32_t addr, const uint8_t *buf, uint32_t len);
    int      (*read)(uint32_t addr, uint8_t *buf, uint32_t len);
    void     (*delay_ms)(uint32_t ms);
} diag_spiflash_conf_t;

#define DIAG_SPI_NOR_DEF_BLK (4096u)

/* ---- DDR 硬件 ECC ----
   硬件前提：ECC 位颗粒已贴装、bootloader 内存训练时使能了 ECC 连接方式（x72），
             错误计数/状态寄存器在上电后可读。缺任一条本项记为缺失。
   判定：不可纠错错误（UE）计数任何增长都判失败；
         可纠错错误（CE）计数按 ce_warn 阈值判定，0 = 只要求"不增长"。 */
typedef struct
{
    uint8_t  present;  /* ECC 位颗粒已贴装且 bootloader 已使能 ECC 连接方式 */
    uint64_t cnt_base; /* 错误计数/状态寄存器基址，0=用芯片层默认（LS2K1500 未确认时为 0） */
    uint32_t ce_warn;  /* 累计可纠错错误告警阈值（0=任何增长即判失败） */
} diag_ecc_conf_t;

/* ---- GMAC 应用层通信诊断 ---- */
#define DIAG_GMAC_COMM_NONE     (0u)
#define DIAG_GMAC_INTERNAL_LB   (1u) /* MAC 内部回环：发包-收包 CRC 比对，不出芯片 */
#define DIAG_GMAC_EXTERNAL      (2u) /* 外部链路：要求板上/背板有 PHY 或环回器 */
typedef struct
{
    uint8_t  mode;     /* DIAG_GMAC_COMM_* */
    uint8_t  ch;       /* GMAC 通道 */
    uint8_t  phy_addr; /* mode=EXTERNAL 时有效 */
    uint64_t desc_base;/* 发送/接收描述符环基址（物理地址，非缓存） */
    uint32_t desc_cnt; /* 描述符个数（>=2，16 字节对齐，0=用默认 4） */
    uint64_t buf_base; /* 报文缓冲区基址（物理地址，非缓存，DMA 可达） */
    uint32_t buf_len;  /* 缓冲区总长度（需容纳 2 帧，0=用默认 4096） */
} diag_gmac_comm_conf_t;

#define DIAG_GMAC_DEF_DESC_CNT (4u)
#define DIAG_GMAC_DEF_BUF_LEN  (4096u)
#define DIAG_GMAC_FRAME_LEN    (64u)  /* 回环帧长（含 CRC），以太网最小帧 */

/* ---- UART 应用层通信诊断 ---- */
#define DIAG_UART_COMM_NONE         (0u)
#define DIAG_UART_INTERNAL_LB       (1u) /* LCR 环回位自发自收，仅 BOOT 阶段 */
#define DIAG_UART_TRAFFIC_WATCH     (2u) /* 只读监控业务收发状态位（帧错/溢出计数） */
typedef struct
{
    uint8_t ch;
    uint8_t mode; /* DIAG_UART_COMM_* */
} diag_uart_comm_conf_t;

/* ---- I2C 通信自检：板上实际挂载的从设备清单 ---- */
typedef struct
{
    uint8_t bus_ch;
    uint8_t addr;   /* 7-bit 从地址 */
    uint8_t reg;    /* 可读写探测寄存器 */
    uint8_t pattern;/* 写入模板 */
    uint8_t mask;   /* 回读比对位 */
} diag_i2c_slave_t;

/* ---- GPIO 直连对：输出翻转 → 输入采样 ---- */
#define DIAG_GPIO_DEV_NODE        (0u) /* LS2K1500 node GPIO 控制器 */
#define DIAG_GPIO_DEV_SOUTHBRIDGE (1u) /* 南桥 GPIO 控制器 */
typedef struct
{
    uint8_t out_dev;
    uint8_t out_pin;
    uint8_t in_dev;
    uint8_t in_pin;
} diag_gpio_pair_t;

/* ---- HPET 与移植层时基的定时精度比对 ----
   硬件前提：HPET 主计数器在上电后持续计数（未被停表），且其计数频率已知。
   诊断方法：同一时间片内取 (main_counter 差值) 与 (now_us 差值)，
             换算后偏差超过 tol_ppm 即判失败。库不写 HPET 任何寄存器。 */
typedef struct
{
    uint32_t cnt_hz;     /* HPET 主计数器频率（LS2K1500 南桥 HPET 通常为 100MHz，随板级时钟树确认） */
    uint32_t tol_ppm;    /* 允许偏差 */
    uint32_t window_us;  /* 单次比对窗口（<= 时间片预算，0=用默认 1000us） */
} diag_hpet_cmp_conf_t;

#define DIAG_HPET_CMP_DEF_WINDOW_US (1000u)
#define DIAG_HPET_CNT_DEF_HZ        (100000000u)

/* ---- SDIO / eMMC 介质读写自检 ----
   硬件前提：介质已由业务驱动完成上电初始化，有一段可反复读写的诊断保留区
             （eMMC GP 分区 / SD 卡专用区域），避开文件系统元数据与固件区。
   读写钩子由板级工程提供（对接既有 mmc 驱动），钩子在临界区内调用、必须忙等。
   库只按 blk_len 对齐读写，不做擦除。 */
typedef struct
{
    uint8_t  ch;        /* 控制器通道号 */
    uint32_t diag_base; /* 诊断保留区起始块地址（块号，非字节偏移） */
    uint32_t diag_len;  /* 诊断区长度（字节） */
    uint32_t blk_len;   /* 块大小（0=用默认 512） */
    int      (*write)(uint32_t blk, const uint8_t *buf, uint32_t len);
    int      (*read)(uint32_t blk, uint8_t *buf, uint32_t len);
    void     (*delay_ms)(uint32_t ms);
} diag_media_conf_t;

#define DIAG_MEDIA_DEF_BLK (512u)

/* ---- 能力位（diag_board_features 输出，供验收与自检清单使用）---- */
#define DIAG_FEAT_PWM_LOOPBACK (0x00000001u)
#define DIAG_FEAT_SPI_NOR      (0x00000002u)
#define DIAG_FEAT_DDR_ECC      (0x00000004u)
#define DIAG_FEAT_GMAC_COMM    (0x00000008u)
#define DIAG_FEAT_UART_COMM    (0x00000010u)
#define DIAG_FEAT_I2C_COMM     (0x00000020u)
#define DIAG_FEAT_GPIO_PAIRS   (0x00000040u)
#define DIAG_FEAT_HPET_CMP     (0x00000080u)
#define DIAG_FEAT_SDIO_RW      (0x00000100u)
#define DIAG_FEAT_EMMC_RW      (0x00000200u)
#define DIAG_FEAT_ALL          (0x000003FFu)

struct diag_board_conf_s
{
    uint32_t size;   /* 必须填 sizeof(diag_board_conf_t) */
    uint32_t version;/* 必须填 DIAG_BOARD_CONF_VERSION */

    /* 外设通道/写许可协商（NULL=不做裁剪，全通道+BOOT 允许写） */
    const diag_periph_conf_t *periphs;
    uint32_t                  periph_cnt;

    /* 各扩展诊断项的硬件前提，NULL/空数组 = 板上不存在或未确认 */
    const diag_pwm_loop_conf_t  *pwm_loop;
    const diag_spiflash_conf_t  *spi_nor;
    const diag_ecc_conf_t       *ecc;
    const diag_gmac_comm_conf_t *gmac_comm;
    const diag_uart_comm_conf_t *uart_comms;
    uint32_t                     uart_comm_cnt;
    const diag_i2c_slave_t      *i2c_slaves;
    uint32_t                     i2c_cnt;
    const diag_gpio_pair_t      *gpio_pairs;
    uint32_t                     gpio_cnt;
    const diag_hpet_cmp_conf_t  *hpet_cmp;
    const diag_media_conf_t     *sdio_media; /* SD 卡座/eMMC 走 SDIO 控制器，NULL=无 */
    const diag_media_conf_t     *emmc_media; /* 板载 eMMC 走 eMMC 控制器，NULL=无 */
};

/* =================================================================================================
 * 4) 配置查询
 * ================================================================================================= */

/* 当前绑定的板级配置（未 diag_init 或未绑定返回 NULL） */
const diag_board_conf_t *diag_board(void);

/* 板级配置推导出的能力位：
   present = 板上具备、对应扩展诊断项已具备开工前提；
   absent  = 板上缺失/未确认（禁用，不算诊断错误）。
   未绑定板级配置时两者均为 0（未知，而非缺失）。 */
int diag_board_features(uint32_t *present, uint32_t *absent);

#ifdef __cplusplus
}
#endif

#endif /* __DIAG_CONFIG_H__ */
