/**************************************************************************************************
 * Filename:   diag_errno.c
 * Purpose:    诊断错误码 -> 可读描述。
 * Source:     取自 src/diag/errno_diag.c。
 * Change:     1) 原实现用 struct errno_diag_info[]（每项 256 字节）承载描述，约 11KB RAM；
 *                本库改为 const 字符串表，只占 ROM/flash，运行期不写。
 *             2) 原表里多行把 err 字段写成 *_REG_WR（应为对应的 *_REG_INIT_VAL），
 *                下标与描述虽然对得上，但字段本身是错的；现在按下标取，不再存冗余字段。
 **************************************************************************************************/

#include "errno_diag.h"

static const char *const g_err_text[] = {
    [ERRNO_START]                         = "no error",
    [ERR_REG_READ_WRITE]                  = "register read/write diagnostic",
    [ERR_ARITHETIC]                       = "arithmetic instruction diagnostic",
    [ERR_SHIFT]                           = "shift instruction diagnostic",
    [ERR_BITWISE]                         = "bitwise instruction diagnostic",
    [ERR_BRANCH]                          = "branch instruction diagnostic",
    [ERR_NORMAL_MEM_ACCESS]               = "normal memory access instruction diagnostic",
    [ERR_BOUNDS_CHECK_MEM_ACCESS]         = "bounds check memory access instruction diagnostic",
    [ERR_ATOMIC_MEM_ACCESS]               = "atomic memory access instruction diagnostic",
    [ERR_BARRIER]                         = "barrier instruction diagnostic",
    [ERR_CRC_CHECK]                       = "crc check instruction diagnostic",
    [ERR_MISC]                            = "misc instruction diagnostic",
    [ERR_FLOAT_ARITHMETIC]                = "float arithmetic instruction diagnostic",
    [ERR_RAM]                             = "ram diagnostic",
    [ERR_RAM_PARA]                        = "ram diagnostic parameter",
    [ERR_CONST_RAM]                       = "const ram (rom) crc diagnostic",
    [ERR_CONST_RAM_PARA]                  = "const ram diagnostic parameter",
    [ERR_REG]                             = "general register diagnostic",
    [ERR_CONF_REG]                        = "chip config register diagnostic",
    [ERR_DMA_REG_INIT_VAL]                = "DMA reg init value diagnostic",
    [ERR_DMA_REG_WR]                      = "DMA reg write/read or cycle-baseline diagnostic",
    [ERR_BRIDGE_INT_CTRL_REG_INIT_VAL]    = "bridge interrupt controller reg init value diagnostic",
    [ERR_BRIDGE_INT_CTRL_REG_WR]          = "bridge interrupt controller reg write/read or baseline diagnostic",
    [ERR_NODE_IO_INT_REG_INIT_VAL]        = "node I/O interrupt reg init value diagnostic",
    [ERR_NODE_IO_INT_REG_WR]              = "node I/O interrupt reg write/read or baseline diagnostic",
    [ERR_EXT_IO_INT_REG_INIT_VAL]         = "extended I/O interrupt reg init value diagnostic",
    [ERR_EXT_IO_INT_REG_WR]               = "extended I/O interrupt reg write/read or baseline diagnostic",
    [ERR_CROSS_SWITCH_REG_INIT_VAL]       = "cross switch reg init value diagnostic",
    [ERR_CROSS_SWITCH_REG_WR]             = "cross switch reg write/read or baseline diagnostic",
    [ERR_CAN_STANDARD_REG_INIT_VAL]       = "CAN standard reg init value diagnostic",
    [ERR_CAN_STANDARD_REG_WR]             = "CAN standard reg write/read or baseline diagnostic",
    [ERR_CAN_EXTENDED_REG_INIT_VAL]       = "CAN extended reg init value diagnostic",
    [ERR_CAN_EXTENDED_REG_WR]             = "CAN extended reg write/read or baseline diagnostic",
    [ERR_NODE_GPIO_REG_INIT_VAL]          = "node GPIO reg init value diagnostic",
    [ERR_NODE_GPIO_REG_WR]                = "node GPIO reg write/read or baseline diagnostic",
    [ERR_SOUTHBRIDGE_GPIO_REG_INIT_VAL]   = "southbridge GPIO reg init value diagnostic",
    [ERR_SOUTHBRIDGE_GPIO_REG_WR]         = "southbridge GPIO reg write/read or baseline diagnostic",
    [ERR_DES_REG_INIT_VAL]                = "DES reg init value diagnostic",
    [ERR_DES_REG_WR]                      = "DES reg write/read or baseline diagnostic",
    [ERR_AES_REG_INIT_VAL]                = "AES reg init value diagnostic",
    [ERR_AES_REG_WR]                      = "AES reg write/read or baseline diagnostic",
    [ERR_PCIE_CONF_REG_INIT_VAL]          = "PCIe ctrl config reg init value diagnostic",
    [ERR_PCIE_CONF_REG_WR]                = "PCIe ctrl config reg write/read or baseline diagnostic",
    [ERR_PCIE_PORT_CONF_REG_INIT_VAL]     = "PCIe port config reg init value diagnostic",
    [ERR_PCIE_PORT_CONF_REG_WR]           = "PCIe port config reg write/read or baseline diagnostic",
    [ERR_SPI_REG_INIT_VAL]                = "SPI reg init value diagnostic",
    [ERR_SPI_REG_WR]                      = "SPI reg write/read or baseline diagnostic",
    [ERR_SPI_PARAMETER]                   = "SPI channel parameter error",
    [ERR_UART_REG_INIT_VAL]               = "UART reg init value diagnostic",
    [ERR_UART_REG_WR]                     = "UART reg write/read or baseline diagnostic",
    [ERR_UART_CLK_REG_INIT_VAL]           = "UART baud/divisor reg init value diagnostic",
    [ERR_UART_CLK_REG_WR]                 = "UART baud/divisor reg write/read diagnostic",
    [ERR_SDIO_REG_INIT_VAL]               = "SDIO reg init value diagnostic",
    [ERR_SDIO_REG_WR]                     = "SDIO reg write/read or baseline diagnostic",
    [ERR_EMMC_REG_INIT_VAL]               = "eMMC reg init value diagnostic",
    [ERR_EMMC_REG_WR]                     = "eMMC reg write/read or baseline diagnostic",
    [ERR_HPET_REG_INIT_VAL]               = "HPET reg init value diagnostic",
    [ERR_HPET_REG_WR]                     = "HPET reg write/read or baseline diagnostic",
    [ERR_I2C_REG_INIT_VAL]                = "I2C reg init value diagnostic",
    [ERR_I2C_REG_WR]                      = "I2C reg write/read or baseline diagnostic",
    [ERR_PWM_REG_INIT_VAL]                = "PWM reg init value diagnostic",
    [ERR_PWM_REG_WR]                      = "PWM reg write/read or baseline diagnostic",
    [ERR_GMAC_REG_INIT_VAL]               = "GMAC reg init value diagnostic",
    [ERR_GMAC_REG_WR]                     = "GMAC reg write/read or baseline diagnostic",
    [ERR_CLK_PARAM]                       = "clock diagnostic parameter",
    [ERR_CLK_FUNC]                        = "clock function diagnostic",
    [ERR_PWM_PARAM]                       = "PWM function diagnostic parameter",
    [ERR_PWM_FUNC]                        = "PWM function diagnostic",
    [ERR_EMMC_PARAM]                      = "eMMC function diagnostic parameter",
    [ERR_CM_FUNC_NO_INIT]                 = "communication function diagnostic: controller not init",
    [ERR_CM_FUNC]                         = "communication function diagnostic",
    [ERR_AES_ENC_FUNC]                    = "AES encrypt function diagnostic",
    [ERR_AES_DEC_FUNC]                    = "AES decrypt function diagnostic",
    [ERR_DES_ENC_FUNC]                    = "DES encrypt function diagnostic",
    [ERR_DES_DEC_FUNC]                    = "DES decrypt function diagnostic",
    [ERR_RNG_FUNC]                        = "RNG function diagnostic",
    [ERR_INT_CTRL_FUNC]                   = "interrupt controller function diagnostic",
    [ERR_GPIO_FUNC]                       = "GPIO function diagnostic",
    [ERR_ROM_EMMC_FUNC_INIT]              = "ROM boot eMMC function diagnostic init",
    [ERR_ROM_NOR_FUNC_INIT]               = "ROM boot NOR function diagnostic init",
    [ERR_ROM_EMMC_FUNC_READ]              = "ROM boot eMMC function diagnostic read",
    [ERR_ROM_NOR_FUNC_READ]               = "ROM boot NOR function diagnostic read",
    [ERR_ROM_EMMC_FUNC]                   = "ROM boot eMMC function diagnostic",
    [ERR_ROM_NOR_FUNC]                    = "ROM boot NOR function diagnostic",
    [ERR_ROM_PARA_FUNC]                   = "ROM boot parameter function diagnostic",
    [ERR_EMMC_FUNC_READ]                  = "eMMC function diagnostic read",
    [ERR_EMMC_FUNC]                       = "eMMC function diagnostic",
    [ERR_SDIO_FUNC_READ]                  = "SDIO function diagnostic read",
    [ERR_SDIO_FUNC]                       = "SDIO function diagnostic",
    [ERR_HPET_FUNC]                       = "HPET function diagnostic",
    [ERR_I2C_FUNC]                        = "I2C function diagnostic",
    [ERR_SPI_FUNC]                        = "SPI function diagnostic",
    [ERR_SPI_NOR_FUNC]                    = "SPI NOR function diagnostic",
    [ERR_DMA_FUNC]                        = "DMA function diagnostic",
    [ERR_PCIE_FUNC_NOFIND]                = "PCIe function diagnostic: device not found",
    [ERR_PCIE_FUNC]                       = "PCIe function diagnostic",
    [ERR_BIT_WIDTH]                       = "register bit width table error",
    [ERR_DIAG_PARAM]                      = "diagnostic port/config parameter error",
    [ERR_DIAG_NOT_INIT]                   = "diagnostic called before diag_init",
    [ERR_DIAG_PHASE]                      = "operation not allowed in current diagnostic phase",
    [ERR_DIAG_WRITE_BLOCKED]              = "peripheral write blocked by run-phase guard",
    [ERR_DIAG_BUDGET]                     = "slice estimated time exceeds the window budget",
    [ERR_DIAG_WS_OVERLAP]                 = "RAM diagnostic workspace out of range",
    [ERR_DIAG_RANGE]                      = "peripheral channel out of range",
    [ERR_UART_LOOPBACK]                   = "UART internal loopback byte mismatch/timeout",
    [ERR_UART_TRAFFIC]                    = "UART traffic watch: line error (OE/PE/FE) observed",
    [ERR_GMAC_LOOPBACK]                   = "GMAC internal loopback frame mismatch",
    [ERR_DDR_ECC]                         = "DDR ECC error counter growing or uncorrectable error",
};

#define ERR_TEXT_COUNT (sizeof(g_err_text) / sizeof(g_err_text[ 0 ]))

/* 表必须覆盖到 ERR_END-1，否则新增错误码会静默落到 "unknown" */
typedef char diag_err_text_count_check[(ERR_TEXT_COUNT == ERR_END) ? 1 : -1];

const char *diag_strerror(int err)
{
    if ((err < 0) || (err >= (int)ERR_TEXT_COUNT) || (g_err_text[ err ] == NULL))
    {
        return "unknown diagnostic error";
    }
    return g_err_text[ err ];
}
