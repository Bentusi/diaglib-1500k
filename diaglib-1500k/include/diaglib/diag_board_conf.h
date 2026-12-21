#ifndef __DIAG_BOARD_CONF_H__
#define __DIAG_BOARD_CONF_H__

/**************************************************************************************************
 * Filename:   diag_board_conf.h
 * Purpose:    板级配置描述。诊断库分三层：
 *               芯片层（寄存器表/复位值，随龙芯型号走，库内自带）；
 *               移植层（diag_port_t，时钟/临界区/日志/工作区）；
 *               板级层（本文件，"这块板子上接了什么、业务占用了什么"）。
 *
 *             约束（裸机）：
 *               - 全部为编译期 const 静态数据，库内不拷贝、不修改、不解析运行期数据；
 *               - 所有子表用 NULL/0/空数组 表示"板上不存在或未确认"，对应诊断项
 *                 在建表时被禁用并计入能力协商结果（diag_board_features），
 *                 禁用≠失败：换板缺硬件不算诊断错误；
 *               - 版本兼容：首字段 size = sizeof(diag_board_conf_t)，新字段只追加在尾部，
 *                 库按 size 判断调用方编译时用的结构版本。
 **************************************************************************************************/

#include <stdint.h>

#define DIAG_BOARD_CONF_VERSION (1u)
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
   硬件前提：板上存在 master 输出到 slave 输入的直连（或 0Ω 可选贴），串阻实贴。 */
typedef struct
{
    uint8_t  master_ch; /* 输出方波的 PWM 通道 */
    uint8_t  slave_ch;  /* 环回接收的 PWM 通道 */
    uint32_t freq_hz;   /* 标称输出频率 */
    uint32_t tol_ppm;   /* 允许频偏（ppm） */
} diag_pwm_loop_conf_t;

/* ---- SPI NOR（固件/ROM 读写诊断）----
   驱动钩子由板级工程提供（对接既有 flash 驱动），任一必需钩子为 NULL 则该项禁用。
   钩子在临界区内被调用，实现必须忙等、不得阻塞。 */
typedef struct
{
    uint8_t  bus_ch;    /* SPI 控制器通道号 */
    uint8_t  cs;        /* 片选 */
    uint32_t diag_base; /* 诊断专用扇区偏移（必须避开参数区/固件区） */
    uint32_t diag_len;  /* 诊断区长度 */
    int      (*erase)(uint32_t addr);
    int      (*write)(uint32_t addr, const uint8_t *buf, uint32_t len);
    int      (*read)(uint32_t addr, uint8_t *buf, uint32_t len);
    void     (*delay_ms)(uint32_t ms);
} diag_spiflash_conf_t;

/* ---- DDR 硬件 ECC ---- */
typedef struct
{
    uint8_t  present;  /* ECC 位颗粒已贴装且 bootloader 已使能 ECC 拓扑 */
    uint64_t cnt_base; /* 错误计数/状态寄存器基址，0=用芯片层默认（LS2K1500） */
} diag_ecc_conf_t;

/* ---- GMAC 应用层通信诊断 ---- */
#define DIAG_GMAC_COMM_NONE     (0u)
#define DIAG_GMAC_INTERNAL_LB   (1u) /* MAC 内部回环：发包-收包 CRC 比对，不出芯片 */
#define DIAG_GMAC_EXTERNAL      (2u) /* 外部链路：要求板上/背板有 PHY 或环回器 */
typedef struct
{
    uint8_t mode;     /* DIAG_GMAC_COMM_* */
    uint8_t ch;       /* GMAC 通道 */
    uint8_t phy_addr; /* mode=EXTERNAL 时有效 */
} diag_gmac_comm_conf_t;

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
    uint8_t mask;   /* 回读比对掩码 */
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

/* ---- HPET 与 CSYSRTC 定时精度比对 ---- */
typedef struct
{
    uint32_t tol_ppm;    /* 允许偏差 */
    uint32_t window_us;  /* 单次比对窗口（<= 时间片预算） */
} diag_hpet_cmp_conf_t;

/* ---- SDIO 读写自检的介质 ---- */
#define DIAG_SDIO_NONE (0u)
#define DIAG_SDIO_CARD (1u) /* SD 卡座，卡须在位 */
#define DIAG_SDIO_EMMC (2u) /* 板载 eMMC */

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
#define DIAG_FEAT_ALL          (0x000001FFu)

typedef struct
{
    uint32_t size;   /* 必须填 sizeof(diag_board_conf_t) */
    uint32_t version;/* 必须填 DIAG_BOARD_CONF_VERSION */

    /* 外设通道/写许可协商（NULL=不做裁剪，全通道+BOOT 可写） */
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
    uint8_t                      sdio_media; /* DIAG_SDIO_* */
} diag_board_conf_t;

#endif /* __DIAG_BOARD_CONF_H__ */
