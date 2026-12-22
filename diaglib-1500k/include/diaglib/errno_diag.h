/**************************************************************************************************
 * Filename:   errno_diag.h
 * Purpose:    本文件对应的合同需求条目如下（其余说明见各函数注释）。
 * 合同需求:   各需求失败时的独立错误码：104~107 对应 R8.3/R8.2/R6.2/R5.2，其余为既有外设码
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#ifndef __ERRNO_DIAG_H__
#define __ERRNO_DIAG_H__

/**************************************************************************************************
 * Filename:   errno_diag.h
 * Purpose:    诊断错误码
 **************************************************************************************************/

#include "diag_api.h"

typedef enum
{
    ERRNO_START = 0,
    ERR_REG_READ_WRITE,
    ERR_ARITHETIC,
    ERR_SHIFT,
    ERR_BITWISE,
    ERR_BRANCH,
    ERR_NORMAL_MEM_ACCESS,
    ERR_BOUNDS_CHECK_MEM_ACCESS,
    ERR_ATOMIC_MEM_ACCESS,
    ERR_BARRIER,
    ERR_CRC_CHECK,
    ERR_MISC,
    ERR_FLOAT_ARITHMETIC,
    ERR_RAM,
    ERR_RAM_PARA,
    ERR_CONST_RAM,
    ERR_CONST_RAM_PARA,
    ERR_REG,
    ERR_CONF_REG,
    ERR_DMA_REG_INIT_VAL,
    ERR_DMA_REG_WR,
    ERR_BRIDGE_INT_CTRL_REG_INIT_VAL,
    ERR_BRIDGE_INT_CTRL_REG_WR,
    ERR_NODE_IO_INT_REG_INIT_VAL,
    ERR_NODE_IO_INT_REG_WR,
    ERR_EXT_IO_INT_REG_INIT_VAL,
    ERR_EXT_IO_INT_REG_WR,
    ERR_CROSS_SWITCH_REG_INIT_VAL,
    ERR_CROSS_SWITCH_REG_WR,
    ERR_CAN_STANDARD_REG_INIT_VAL,
    ERR_CAN_STANDARD_REG_WR,
    ERR_CAN_EXTENDED_REG_INIT_VAL,
    ERR_CAN_EXTENDED_REG_WR,
    ERR_NODE_GPIO_REG_INIT_VAL,
    ERR_NODE_GPIO_REG_WR,
    ERR_SOUTHBRIDGE_GPIO_REG_INIT_VAL,
    ERR_SOUTHBRIDGE_GPIO_REG_WR,
    ERR_DES_REG_INIT_VAL,
    ERR_DES_REG_WR,
    ERR_AES_REG_INIT_VAL,
    ERR_AES_REG_WR,
    ERR_PCIE_CONF_REG_INIT_VAL,
    ERR_PCIE_CONF_REG_WR,
    ERR_PCIE_PORT_CONF_REG_INIT_VAL,
    ERR_PCIE_PORT_CONF_REG_WR,
    ERR_SPI_REG_INIT_VAL,
    ERR_SPI_REG_WR,
    ERR_SPI_PARAMETER,
    ERR_UART_REG_INIT_VAL,
    ERR_UART_REG_WR,
    ERR_UART_CLK_REG_INIT_VAL,
    ERR_UART_CLK_REG_WR,
    ERR_SDIO_REG_INIT_VAL,
    ERR_SDIO_REG_WR,
    ERR_EMMC_REG_INIT_VAL,
    ERR_EMMC_REG_WR,
    ERR_HPET_REG_INIT_VAL,
    ERR_HPET_REG_WR,
    ERR_I2C_REG_INIT_VAL,
    ERR_I2C_REG_WR,
    ERR_PWM_REG_INIT_VAL,
    ERR_PWM_REG_WR,
    ERR_GMAC_REG_INIT_VAL,
    ERR_GMAC_REG_WR,
    ERR_CLK_PARAM,
    ERR_CLK_FUNC,
    ERR_PWM_PARAM,
    ERR_PWM_FUNC,
    ERR_EMMC_PARAM,
    ERR_CM_FUNC_NO_INIT,
    ERR_CM_FUNC,
    ERR_AES_ENC_FUNC,
    ERR_AES_DEC_FUNC,
    ERR_DES_ENC_FUNC,
    ERR_DES_DEC_FUNC,
    ERR_RNG_FUNC,
    ERR_INT_CTRL_FUNC,
    ERR_GPIO_FUNC,
    ERR_ROM_EMMC_FUNC_INIT,
    ERR_ROM_NOR_FUNC_INIT,
    ERR_ROM_EMMC_FUNC_READ,
    ERR_ROM_NOR_FUNC_READ,
    ERR_ROM_EMMC_FUNC,
    ERR_ROM_NOR_FUNC,
    ERR_ROM_PARA_FUNC,
    ERR_EMMC_FUNC_READ,
    ERR_EMMC_FUNC,
    ERR_SDIO_FUNC_READ,
    ERR_SDIO_FUNC,
    ERR_HPET_FUNC,
    ERR_I2C_FUNC,
    ERR_SPI_FUNC,
    ERR_SPI_NOR_FUNC,
    ERR_DMA_FUNC,
    ERR_PCIE_FUNC_NOFIND,
    ERR_PCIE_FUNC,
    ERR_BIT_WIDTH,

    /* ---- diaglib-1500k 新增（追加在末尾，不打乱既有编号）---- */
    ERR_DIAG_PARAM,        /* 端口/配置参数非法 */
    ERR_DIAG_NOT_INIT,     /* 未 diag_init 就调用诊断 */
    ERR_DIAG_PHASE,        /* 阶段不允许该操作（如运行期请求写诊断） */
    ERR_DIAG_WRITE_BLOCKED,/* 运行期发生被拦截的外设写请求（配置越界，属库使用错误） */
    ERR_DIAG_BUDGET,       /* 单个时间片标称耗时超过窗口时间窗，需要拆分或降配 */
    ERR_DIAG_WS_OVERLAP,   /* RAM 工作区配置越界 */
    ERR_DIAG_RANGE,        /* 通道号超出该外设支持范围 */

    /* ---- 功能级诊断新增（对应板级配置的九项扩展能力）----
       其余功能项复用既有码：ERR_PWM_FUNC / ERR_I2C_FUNC / ERR_GPIO_FUNC /
       ERR_SPI_NOR_FUNC / ERR_SDIO_FUNC / ERR_EMMC_FUNC / ERR_HPET_FUNC */
    ERR_UART_LOOPBACK,     /* UART 内部环回：发出与收回的字节不一致 */
    ERR_UART_TRAFFIC,      /* UART 运行期流量监控：持续出现帧错误/奇偶错/溢出 */
    ERR_GMAC_LOOPBACK,     /* GMAC 内部回环：收发报文不一致 */
    ERR_DDR_ECC,           /* DDR ECC：错误计数增长或出现不可纠错错误 */
    ERR_END,
} errno_diag;

/* 错误码条数（供清单工具与静态表校验） */
#define DIAG_ERRNO_COUNT (ERR_END)

/* 供库内使用的日志宏：走移植层 log，未提供 log 时静默 */
void diag_log(const char *fmt, ...);
#define DIAG_LOG(...) diag_log(__VA_ARGS__)

#endif /* __ERRNO_DIAG_H__ */
