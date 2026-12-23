/**************************************************************************************************
 * Filename:   diag_errno.c
 * Purpose:    诊断错误码 -> 可读描述字符串的静态查表实现。
 *
 * 需求牵引用途：
 *   所有需求（R2.1~R2.3 寄存器级、R3.1 指令集、R5.1 内存/常量区、以及 R1/R4/R5.2/
 *   R6.2/R7.2/R7.3/R8.2/R8.3/R9.2/R10.2/R11.2/R12.2 功能级）失败时都通过错误码上报，
 *   日志和验收报告需要把整数码翻译成人能看懂的描述。本表按 errno_diag.h 的枚举顺序
 *   逐项列出说明，未新增/删除需求项前不需要改动；新增错误码时必须同时在枚举末尾
 *   和本表补行，文件末尾的编译期长度断言会强制检查，防止漏配后静默显示 unknown。
 *
 * 历史改动（为什么这样实现）：
 *   1) 原实现用 struct errno_diag_info[]（每项 256 字节）承载描述，约 11KB RAM；
 *      本库改为 const 字符串表，只占只读存储区（ROM/flash），运行期不写，适合裸机小内存；
 *   2) 原表里多行把 err 字段写成 *_REG_WR（应为对应的 *_REG_INIT_VAL），下标与描述
 *      虽然对得上，但字段本身是错的；现在直接按下标取表，不再保存冗余的错误码字段，
 *      避免维护两份编号；
 *   3) 新增 diaglib-1500k 的库使用错误码（ERR_DIAG_*）与四项功能级专用错误码
 *      （UART 环回/流量、GMAC 回环、DDR ECC），均追加在末尾，保持旧编号不变。
 **************************************************************************************************/

#include "errno_diag.h"

/*
 * 错误码描述表：下标必须等于 errno_diag.h 中的枚举值。
 * 描述使用简短英文短语，既能直接打印到串口日志，也便于主机测试比较关键字；
 * 不要在这里做格式化或动态分配，保持静态常量，保证裸机环境可用。
 * 表项按类别排列：指令类 -> RAM/ROM -> 通用/配置寄存器 -> 各外设寄存器 ->
 * 各外设功能 -> 芯片基础/库使用/功能级新增码。
 * 使用指定下标初始化（designated initializer）而不是顺序初始化，是为了让枚举增删时
 * 编译器能检查下标是否存在，并确保某个码漏配时对应位置为 NULL、在测试里被查出来。
 */
/*
 * 说明文字使用英文而非中文，原因有两个：
 *   1) 裸机工程的串口打印字库通常只包含 ASCII，英文短语不会变成乱码；
 *   2) 主机测试用 strstr 检查关键字，英文描述在不同编译器/编码环境下更稳定。
 * 新增错误码时按 errno_diag.h 的枚举顺序在末尾补一行，并保留末尾编译期断言。
 */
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
    /* ---- 指令/内存类：逐项对应 R3.1 各类指令与 R5.1 RAM/常量区检查 ---- */
    [ERR_RAM]                             = "ram diagnostic",
    [ERR_RAM_PARA]                        = "ram diagnostic parameter",
    [ERR_CONST_RAM]                       = "const ram (rom) crc diagnostic",
    [ERR_CONST_RAM_PARA]                  = "const ram diagnostic parameter",
    [ERR_REG]                             = "general register diagnostic",
    [ERR_CONF_REG]                        = "chip config register diagnostic",
    /* ---- 寄存器类：每外设区分“初值不符”与“读写/基准不符”两种错误 ---- */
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
    /*
     * ---- 功能类：描述“回环/探测/计数”等动态行为失败，与寄存器静态检查区分 ----
     * ERR_*_PARAM 表示板级配置参数不合法（例如缺少回调、通道越界），不是硬件坏；
     * ERR_*_FUNC 表示功能激励已发出但没有得到预期响应；*_INIT 表示控制器尚未初始化。
     */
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
    /* ---- 库使用类：调用顺序/时间窗/只读约束等库级问题，与具体外设无关 ---- */
    [ERR_BIT_WIDTH]                       = "register bit width table error",
    [ERR_DIAG_PARAM]                      = "diagnostic port/config parameter error",
    [ERR_DIAG_NOT_INIT]                   = "diagnostic called before diag_init",
    [ERR_DIAG_PHASE]                      = "operation not allowed in current diagnostic phase",
    [ERR_DIAG_WRITE_BLOCKED]              = "peripheral write blocked by run-phase guard",
    [ERR_DIAG_BUDGET]                     = "slice estimated time exceeds the window budget",
    [ERR_DIAG_WS_OVERLAP]                 = "RAM diagnostic workspace out of range",
    [ERR_DIAG_RANGE]                      = "peripheral channel out of range",
    /* ---- 功能级扩展码：追加在末尾，保持既有错误码编号不变 ---- */
    [ERR_UART_LOOPBACK]                   = "UART internal loopback byte mismatch/timeout",
    [ERR_UART_TRAFFIC]                    = "UART traffic watch: line error (OE/PE/FE) observed",
    [ERR_GMAC_LOOPBACK]                   = "GMAC internal loopback frame mismatch",
    [ERR_DDR_ECC]                         = "DDR ECC error counter growing or uncorrectable error",
};

#define ERR_TEXT_COUNT (sizeof(g_err_text) / sizeof(g_err_text[ 0 ]))

/*
 * 表长度必须与 ERR_END 一致：少一项会导致新增错误码查表越界，多一项则说明枚举
 * 与描述不同步。用编译期负数数组断言，把问题提前到编译阶段而不是运行期。
 */
typedef char diag_err_text_count_check[(ERR_TEXT_COUNT == ERR_END) ? 1 : -1];

/*
 * 把错误码翻译成可读描述；越界或空项返回 "unknown diagnostic error"，
 * 永不返回空指针，调用方可以直接 printf("%s", diag_strerror(err))。
 */
/*
 * 把错误码翻译成可读文本。
 * 传入 0 返回“成功”类描述；遇到未知或越界错误码时返回固定的 unknown 文本，
 * 保证任何输入都不会越界访问表，也不会返回空指针。
 */
const char *diag_strerror(int err)
{
    if ((err < 0) || (err >= (int)ERR_TEXT_COUNT) || (g_err_text[ err ] == NULL))
    {
        return "unknown diagnostic error";
    }
    return g_err_text[ err ];
}
