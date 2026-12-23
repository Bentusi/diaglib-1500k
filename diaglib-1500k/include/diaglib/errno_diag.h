/**************************************************************************************************
 * Filename:   errno_diag.h
 * Purpose:    诊断错误码定义、错误描述接口与库内日志宏。
 *
 * 需求牵引（合同 CMIOT-202602458 各条原子需求失败时的上报口径）：
 *   诊断不能只告诉调用方“失败了”，还要能定位到是哪一类诊断、哪项需求未满足，
 *   因此本文件为每类检查保留独立错误码，并与 docs/代码清单.xlsx「错误码清单」一致：
 *     - R2.1/R2.2/R2.3 寄存器级需求：各外设的 *_REG_INIT_VAL（初值不符）与
 *       *_REG_WR（读写模板不符 / 运行期基准漂移）；
 *     - R3.1 指令集需求：按指令类别区分 ERR_ARITHETIC / ERR_SHIFT / ERR_BITWISE /
 *       ERR_BRANCH / ERR_MEM_ACCESS 等，便于判断是哪类执行单元异常；
 *     - R5.1 内存/常量区需求：ERR_RAM / ERR_RAM_PARA / ERR_CONST_RAM / ERR_CONST_RAM_PARA；
 *     - R8.3 UART 应用层环回与 R8.2 运行期线路状态：ERR_UART_LOOPBACK / ERR_UART_TRAFFIC；
 *     - R6.2 GMAC 内部回环：ERR_GMAC_LOOPBACK；
 *     - R5.2 DDR 硬件 ECC 监测：ERR_DDR_ECC；
 *     - 其他功能级需求复用既有外设码（ERR_PWM_FUNC、ERR_SPI_NOR_FUNC、ERR_I2C_FUNC、
 *       ERR_GPIO_FUNC、ERR_HPET_FUNC、ERR_SDIO_FUNC / ERR_EMMC_FUNC 等）。
 *
 * 编号兼容约定：
 *   枚举前半段沿用原工程编号，新增错误码全部追加在末尾，绝不从中间插入或删改，
 *   否则新库与旧业务/诊断报告对不上号。ERR_END 仅用于统计错误码总数与编译期
 *   表长度校验，不是可上报的错误码。
 *
 * 阅读提示：错误码只是整数编号，便于程序判断；给人看的说明由 diag_strerror()
 * 从 src/diag_errno.c 的字符串表取出，主机模拟与板端日志都会打印“数字 + 描述”。
 **************************************************************************************************/

#ifndef __ERRNO_DIAG_H__
#define __ERRNO_DIAG_H__

#include "diag_api.h"

/*
 * 枚举顺序就是错误码编号：0 表示“没有错误”，其后按类别排列。
 * 注意不要插入/重排已有项，否则历史日志和验收脚本中的编号会错位；
 * 下面每个分组开头的注释说明该组服务于哪类需求，新增项请放在对应组末尾。
 */
typedef enum
{
    /* 起始值：0 表示诊断成功，不是失败码 */
    ERRNO_START = 0,
    /* 既有编号起点：ERR_REG_READ_WRITE 为通用寄存器读写检查，之后按指令类别排列 */
    ERR_REG_READ_WRITE,
    /* 指令类别（对应 R3.1）；每一类独立编号便于定位异常执行单元 */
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
    /* R5.1 内存与交付-2 常量区：*_PARA 表示配置参数错误，不是硬件故障 */
    ERR_RAM,
    ERR_RAM_PARA,
    ERR_CONST_RAM,
    ERR_CONST_RAM_PARA,
    /* 通用寄存器（r0~r31）与芯片配置寄存器（44 项顶层配置） */
    ERR_REG,
    ERR_CONF_REG,
    /* 以下为各外设寄存器：每组两个码，*_INIT_VAL 初值不符，*_WR 读写/基准不符 */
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
    /* SPI 参数错误与 UART 分频模式切换视图单独成码，便于与普通寄存器检查区分 */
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

    /* ---- diaglib-1500k 新增（追加在末尾，不打乱既有编号）----
       这组错误码用于“库使用方式/配置”类问题，而不是硬件损坏：
         参数非法、未初始化就调用、阶段不允许、运行期写被拦截、时间窗预算不足、
         RAM 工作区越界、通道号超范围。看到这些码应先检查移植配置与调用顺序。 */
    ERR_DIAG_PARAM,        /* 端口/配置参数非法（空指针、必需回调缺失、工作区不合法等） */
    ERR_DIAG_NOT_INIT,     /* 未 diag_init 就调用诊断 */
    ERR_DIAG_PHASE,        /* 当前阶段不允许该操作（例如运行期请求写型诊断） */
    ERR_DIAG_WRITE_BLOCKED,/* 运行期发生被拦截的外设写请求（寄存器表配置越界，属库使用错误） */
    ERR_DIAG_BUDGET,       /* 单个时间片预计耗时超过时间窗，需要拆分或降低规模 */
    ERR_DIAG_WS_OVERLAP,   /* RAM 工作区配置越界/长度不对齐 */
    ERR_DIAG_RANGE,        /* 通道号超出该外设支持范围 */

    /*
     * 功能级诊断新增（对应板级配置的九项扩展能力）。
     * 这些码表示“已经发出激励但行为不符合预期”，与寄存器读写失败区分：
     *   - ERR_UART_TRAFFIC 用于运行期只读监测，持续观察到帧错/奇偶错/溢出才报；
     *   - ERR_DDR_ECC 表示 ECC 错误计数增长或出现不可纠错错误；
     *   - ERR_GMAC_LOOPBACK 表示内部回环收发报文不一致。
     */
    /* ---- 功能级诊断新增（对应板级配置的九项扩展能力）----
       其余功能项复用既有码：ERR_PWM_FUNC / ERR_I2C_FUNC / ERR_GPIO_FUNC /
       ERR_SPI_NOR_FUNC / ERR_SDIO_FUNC / ERR_EMMC_FUNC / ERR_HPET_FUNC。
       新增码只覆盖原错误码语义无法区分的场景：UART 内部环回、UART 运行期线路错误、
       GMAC 内部回环、DDR ECC 计数异常。 */
    ERR_UART_LOOPBACK,     /* UART 内部环回：发出与收回的字节不一致或超时 */
    ERR_UART_TRAFFIC,      /* UART 运行期流量监控：持续出现帧错误/奇偶错/溢出 */
    ERR_GMAC_LOOPBACK,     /* GMAC 内部回环：收发报文不一致 */
    ERR_DDR_ECC,           /* DDR ECC：错误计数增长或出现不可纠错错误 */
    ERR_END,               /* 哨兵：错误码总数，不可作为诊断结果上报 */
} errno_diag;

/* 错误码条数（供清单工具与静态表长度断言使用） */
#define DIAG_ERRNO_COUNT (ERR_END)

/*
 * 库内日志输出：由移植层 port->log 回调统一打印，未提供 log 时静默丢弃。
 * 之所以在头文件里声明而不是让每个文件直接调用 printf，是为了不把诊断库绑定到
 * 某个具体 libc/打印驱动；板端可接 vprintk，主机可接 printf。
 */
void diag_log(const char *fmt, ...);
#define DIAG_LOG(...) diag_log(__VA_ARGS__)

#endif /* __ERRNO_DIAG_H__ */
