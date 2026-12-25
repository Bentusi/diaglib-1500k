/****************************************************************################################**
 * Filename:   diag_pcie.c
 * Purpose:    LS2K1500 PCIe 寄存器诊断：根复合体配置空间与端口配置空间。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R2.1 / R2.2 / R2.3 的芯片寄存器覆盖面扩展（PCIe 配置空间视图）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 *
 * 需求对应与硬件约束：
 *   PCIe 配置空间分为根复合体配置头（设备标识、命令、BAR、电源管理、中断等）
 *   和端口配置区（链路控制/状态、流控、中断使能位、地址译码与 MSI 等）。厂商/设备
 *   ID 等出厂只读标识作为运行期基准最可靠；命令/BAR/端口地址译码可能被 BIOS
 *   或业务合法重配，因此不标 CYCLE_READ，只在上电阶段做初值与读写自检。
 *   状态/清除/只读实时寄存器标 NO_NEED_DIAG，避免写模板影响链路。
 *   两组的基址分别来自内部地址窗口和 PCI 配置地址映射，通道均只有 1 个。
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

/* pcie寄存器描述
 * 只标配置空间里出厂即固定的只读标识（VID/DID）做基准：其余头寄存器
 * （命令/ BAR/中断路由）可能被 BIOS 或业务重配，标了会把正常重配误报为位翻转。
 * 2026-12 板端首测修正：BAR 类寄存器的硬连线位不得进 mask——CNL_BAR bit2 是
 * 64 位类型指示（恒 1）、IOBASE/IOLMT bit0（PCI-PCI 桥规定恒 1）、PMBASE/PMLMT
 * bit0（规范保留恒 1），这些位写不进属正常硬件行为，此前 mask 把它们算进比较，
 * 写模板自检必误报。 */
static reg_t pcie_config_reg[] = {
    {"VID", 0x0000000000000014, 0x00, 0x000000000000FFFF, 16, INIT_VALUE | CYCLE_READ, 0},
    {"DID", 0x0000000000007A79, 0x02, 0x000000000000FFFF, 16, INIT_VALUE | CYCLE_READ, 0},
    {"PCICMD", 0x0000000000000147, 0x04, 0x000000000000FFFF, 16, INIT_VALUE, 0},
    {"PCISTS", 0x0000000000000010, 0x06, 0x000000000000FFFF, 16, NO_NEED_DIAG, 0},
    {"RID", 0x0000000000000000, 0x08, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"PI", 0x0000000000000000, 0x09, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"SCC", 0x0000000000000004, 0x0A, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"BCC", 0x0000000000000006, 0x0B, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"CLS", 0x0000000000000008, 0x0C, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"PLT", 0x0000000000000000, 0x0D, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"HEADTYP", 0x0000000000000001, 0x0E, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"CNL_BAR", 0x000000004165d004, 0x10, 0x00000000FFFFF000, 64, INIT_VALUE | READ_WRITE, 0},
    {"PBNUM", 0x0000000000000000, 0x18, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE, 0},
    {"SBNUM", 0x0000000000000001, 0x19, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE, 0},
    {"SuBNUM", 0x0000000000000001, 0x1A, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE, 0},
    {"SLT", 0x0000000000000000, 0x1B, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"IOBASE", 0x0000000000000041, 0x1C, 0x00000000000000F0, 8, INIT_VALUE | READ_WRITE, 0},
    {"IOLMT", 0x0000000000000041, 0x1D, 0x00000000000000F0, 8, INIT_VALUE | READ_WRITE, 0},
    {"SSTS", 0x0000000000000000, 0x1E, 0x000000000000FFFF, 16, NO_NEED_DIAG, 0},
    {"MBASE", 0x0000000000004140, 0x20, 0x000000000000FFF0, 16, INIT_VALUE | READ_WRITE, 0},
    {"MLMT", 0x0000000000004140, 0x22, 0x000000000000FFF0, 16, INIT_VALUE | READ_WRITE, 0},
    {"PMBASE", 0x0000000000004141, 0x24, 0x000000000000FFF0, 16, INIT_VALUE | READ_WRITE, 0},
    {"PMLMT", 0x0000000000004141, 0x26, 0x000000000000FFF0, 16, INIT_VALUE | READ_WRITE, 0},
    {"PMBU32", 0x0000000000000000, 0x28, 0x000000000000FFFF, 16, INIT_VALUE | READ_WRITE, 0},
    {"PMLU32", 0x0000000000000000, 0x2C, 0x000000000000FFFF, 16, INIT_VALUE | READ_WRITE, 0},
    {"IOBU", 0x0000000000000002, 0x30, 0x000000000000FFFF, 16, INIT_VALUE | READ_WRITE, 0},
    {"IOLMTU", 0x0000000000000002, 0x32, 0x000000000000FFFF, 16, INIT_VALUE | READ_WRITE, 0},
    {"CAPP", 0x0000000000000040, 0x34, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"INT_LN", 0x0000000000000000, 0x3C, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE, 0},
    {"INT_PN", 0x0000000000000001, 0x3D, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"BCTRL", 0x0000000000000000, 0x3E, 0x000000000000FFFF, 16, INIT_VALUE, 0}};
#define PCIE_CONFIG_REG_SIZE (sizeof(pcie_config_reg) / sizeof(pcie_config_reg[ 0 ]))

/* pcie端口配置寄存器描述
 * 同样不标 CYCLE_READ：端口控制/地址译码寄存器在链路重训练或资源重分配时会被重写，
 * 没有稳定的运行期基准可比。 */
static reg_t pcie_port_config_reg[] = {
    /* PCIe端口控制寄存器 0 */
    {"PCIE_PORT_CTRL0", 0x00000000e8ff004c, 0x00, 0x0000000007FFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* PCIe端口控制寄存器 1 */
    {"PCIE_PORT_CTRL1", 0x0000000000000000, 0x04, 0x000000000000001F, 32, INIT_VALUE, 0},

    /* PCIe端口状态寄存器 0 */
    {"PCIE_PORT_STS0", 0x00000000000002CF, 0x08, 0x000000007FFFFFFF, 32, NO_NEED_DIAG, 0},

    /* PCIe端口状态寄存器 1 */
    {"PCIE_PORT_STS1", 0x0000000001000000, 0x0C, 0x000000003FFFFFFF, 32, NO_NEED_DIAG, 0},

    /* 用户定义消息ID寄存器 */
    {"USER_MSG_ID", 0x0000000000007FFF, 0x10, 0x0000000000030000, 32, INIT_VALUE, 0},

    /* 流控观察寄存器 0 */
    {"PCIE_FLOW_CTRL0", 0x0000000000000000, 0x14, 0x00000000FFFFFFFF, 32, NO_NEED_DIAG, 0},

    /* PCIe端口中断状态寄存器 */
    {"PCIE_PORT_INT_STS", 0x0000000001000000, 0x18, 0x00000000FFFFFFFF, 32, NO_NEED_DIAG, 0},

    /* PCIe端口中断清除寄存器 */
    {"PCIE_PORT_INT_CLR", 0x0000000001000000, 0x1c, 0x00000000FFFFFFFF, 32, NO_NEED_DIAG, 0},

    /* PCIe端口中断使能/屏蔽寄存器 */
    {"PCIE_PORT_INT_MASK", 0x000000002bffffff, 0x20, 0x00000000FFFFFFFF, 32, NO_NEED_DIAG, 0},

    /* PCIe端口控制寄存器 2 */
    {"PCIE_PORT_CTRL2", 0x0000000000000000, 0x24, 0x000000000000000F, 32, INIT_VALUE | READ_WRITE, 0},

    /* PCIe端口控制和状态寄存器 */
    {"PCIE_PORT_CSR", 0x000000000b000000, 0x28, 0x000000000001FFFF, 32, INIT_VALUE, 0},

    /* 用户定制消息发送寄存器 0 */
    {"USER_MSG_SEND0", 0x0000000000000000, 0x38, 0x0000000000FFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* 用户定制消息发送寄存器 1 */
    {"USER_MSG_SEND1", 0x0000000000000000, 0x3c, 0x0000000000FFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* 用户定制消息发送寄存器 2 */
    {"USER_MSG_SEND2", 0x0000000000000000, 0x40, 0x00000000FFFFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* 用户定制消息发送寄存器 3 */
    {"USER_MSG_SEND3", 0x0000000000000000, 0x44, 0x00000000FFFFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* 流控观察寄存器 1 */
    {"PCIE_FLOW_CTRL1", 0x0000000000000000, 0x48, 0x00000000FFFFFFFF, 32, NO_NEED_DIAG, 0},

    /* MSI消息发送寄存器 */
    {"MSI_MSG_SNED", 0x0000000000000000, 0x5c, 0x0000000000000FFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* 地址译码比较位寄存器 0 */
    {"ADDR_CONV_MASK0", 0x0000000000000000, 0x68, 0x00000000FFFFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* 地址译码比较位寄存器 1 */
    {"ADDR_CONV_MASK1", 0x0000000000000000, 0x6c, 0x00000000FFFFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* 地址译码转换寄存器 0 */
    {"ADDR_CONV0", 0x0000000000000000, 0x70, 0x00000000FFFFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* 地址译码转换寄存器 1 */
    {"ADDR_CONV1", 0x0000000000000000, 0x74, 0x00000000FFFFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* 用户定义消息数据负载读取端口 0 */
    {"USER_MSG_DATA0", 0x0000000000000000, 0x78, 0x00000000FFFFFFFF, 32, NO_NEED_DIAG, 0},

    /* 用户定义消息数据负载读取端口 1 */
    {"USER_MSG_DATA1", 0x0000000000000000, 0x7C, 0x00000000FFFFFFFF, 32, NO_NEED_DIAG, 0},

    /* EP模式地址译码比较位寄存器 0 */
    {"EP_ADDR_MASK0", 0x0000000000000000, 0x80, 0x00000000FFFFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* EP模式地址译码比较位寄存器 1 */
    {"EP_ADDR_MASK1", 0x0000000000000000, 0x84, 0x00000000FFFFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* EP模式地址译码转换地址寄存器 0 */
    {"EP_ADDR_CONV0", 0x0000000000000000, 0x88, 0x00000000FFFFFFFF, 32, INIT_VALUE | READ_WRITE, 0},

    /* EP模式地址译码转换地址寄存器 1 */
    {"EP_ADDR_CONV1", 0x0000000000000000, 0x8C, 0x00000000FFFFFFFF, 32, INIT_VALUE | READ_WRITE, 0},
};
#define PCIE_PORT_CONFIG_REG_SIZE (sizeof(pcie_port_config_reg) / sizeof(pcie_port_config_reg[ 0 ]))

/* 根复合体配置空间基址：内部 0x1a004800 地址窗口，单实例。 */
static uint64_t pcie_conf_base(uint64_t ch)
{
    (void)ch;
    return TO_UNCAC(0x1a004800);
}

/* PCIe 端口配置空间基址：PCI 设备 9、功能 0 的配置窗口。 */
static uint64_t pcie_port_conf_base(uint64_t ch)
{
    (void)ch;
    return PCI_ADDR(9, 0);
}

/* 根复合体配置寄存器诊断入口：统一引擎按阶段检查并映射为 PCIe 配置错误码。 */
int diag_pcie_conf_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(pcie_conf_base(ch), pcie_config_reg, PCIE_CONFIG_REG_SIZE, phase),
                            ERR_PCIE_CONF_REG_INIT_VAL, ERR_PCIE_CONF_REG_WR);
}

/* PCIe 端口配置寄存器诊断入口：与配置头共用引擎，错误码独立。 */
int diag_pcie_port_conf_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(pcie_port_conf_base(ch), pcie_port_config_reg, PCIE_PORT_CONFIG_REG_SIZE, phase),
                            ERR_PCIE_PORT_CONF_REG_INIT_VAL, ERR_PCIE_PORT_CONF_REG_WR);
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_pcie_conf = GRP("pcie_conf", 1, pcie_conf_base, pcie_config_reg, PCIE_CONFIG_REG_SIZE);

const diag_reg_group_t diag_grp_pcie_port_conf = GRP("pcie_port_conf", 1, pcie_port_conf_base, pcie_port_config_reg,
                                                     PCIE_PORT_CONFIG_REG_SIZE);
