/****************************************************************################################**
 * Filename:   diag_intctrl.c
 * Purpose:    LS2K1500 中断控制器寄存器诊断：桥中断控制器、node IO 中断、扩展 IO 中断。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R2.1 / R2.2 / R2.3 的芯片寄存器覆盖面扩展（中断控制器与 IO 中断路由）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

#define BRIDGE_INT_CHANNEL   (1)

/* 桥中断控制器寄存器描述 */
static reg_t bridge_int_ctrl_reg[] = {
    {"int_apic_id", 0x003f000107000000, 0x0000, 0xffffffffffffffff, 64, INIT_VALUE | CYCLE_READ, 0},
    {"int_mask", 0xffffffffffffffff, 0x0020, 0xffffffffffffffff, 64, INIT_VALUE, 0},
    {"msi_en", 0xffffffffffffffff, 0x0040, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"intedge", 0x0000000000000000, 0x0060, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"intclr", 0x0000000000000000, 0x0080, 0x0000000000000000, 64, NO_NEED_DIAG, 0},
    {"soft_int", 0x0000000000000000, 0x00a0, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"auto_ctrl0", 0x0000000000000000, 0x00c0, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"auto_ctrl1", 0x0000000000000000, 0x00e0, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},

    {"route_entry_0", 0x0101010101010101, 0x0100, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"route_entry_8", 0x0101010101010101, 0x0108, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"route_entry_16", 0x0101010101010101, 0x0110, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"route_entry_24", 0x0101010101010101, 0x0118, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"route_entry_32", 0x0101010101010101, 0x0120, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"route_entry_40", 0x0101010101010101, 0x0128, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"route_entry_48", 0x0101010101010101, 0x0130, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"route_entry_56", 0x0101010101010101, 0x0138, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},

    {"msi_vector0", 0x0706050403020100, 0x0200, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"msi_vector8", 0x0f0e0d0c0b0a0908, 0x0208, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"msi_vector16", 0x1716151413121110, 0x0210, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"msi_vector24", 0x1f1e1d1c1b1a1918, 0x0218, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"msi_vector32", 0x2726252423222120, 0x0220, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"msi_vector40", 0x2f2e2d2c2b2a2928, 0x0228, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"msi_vector48", 0x3736353433323130, 0x0230, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
    {"msi_vector56", 0x3f3e3d3c3b3a3938, 0x0238, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},

    {"intisr_0", 0x0000000000000000, 0x0300, 0xffffffffffffffff, 64, INIT_VALUE, 0},
    {"intisr_1", 0x0000000000000000, 0x0320, 0xffffffffffffffff, 64, INIT_VALUE, 0},
    {"intirr", 0x0000000200004020, 0x0380, 0xffffffffffffffff, 64, NO_NEED_DIAG, 0},
    {"intisr", 0x0000000000000000, 0x03a0, 0xffffffffffffffff, 64, INIT_VALUE, 0},
    {"int_polarity", 0x0000000000000000, 0x03e0, 0xffffffffffffffff, 64, INIT_VALUE | READ_WRITE, 0},
};
#define BRIDGE_INT_CTRL_REG_SIZE (sizeof(bridge_int_ctrl_reg) / sizeof(bridge_int_ctrl_reg[ 0 ]))

/* node上的io中断寄存器描述
 * CYCLE_READ 标中断路由 entry0~15：路由是上电一次性写定的映射，运行期被翻转就意味着
 * 业务收不到中断，属于最该盯的静态配置。
 * intisr/intenset/intenclr 是实时状态与写清入口，inten 可能被业务临时屏蔽，均不比对。 */
static reg_t node_io_int_reg[] = {
    {"intisr", 0x0, 0x1420, 0x00000000FFFFFFFF, 32, INIT_VALUE, 0},               /* 中断状态寄存器 */
    {"inten", 0x400, 0x1424, 0x00000000FFFFFFFF, 32, INIT_VALUE, 0},              /* 中断使能状态寄存器 */
    {"intenset", 0x0, 0x1428, 0x00000000FFFFFFFF, 32, INIT_VALUE, 0},             /* 设置中断使能寄存器 */
    {"intenclr", 0x0, 0x142C, 0x00000000FFFFFFFF, 32, INIT_VALUE, 0},             /* 清除中断使能寄存器 */
    {"intedge", 0x0, 0x1434, 0x00000000FFFFFFFF, 32, INIT_VALUE | READ_WRITE, 0}, /* 触发方式寄存器 */

    /* 处理器核专用中断状态寄存器 */
    {"core0_intisr", 0x0, 0x1440, 0x00000000FFFFFFFF, 32, INIT_VALUE, 0}, /* core0中断状态 */
    {"core1_intisr", 0x0, 0x1448, 0x00000000FFFFFFFF, 32, INIT_VALUE, 0}, /* core1中断状态 */

    /* 中断路由寄存器（entry0-entry15） */
    {"entry0", 0x0, 0x1400, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},   /* GPIO24/16/8/0中断路由 */
    {"entry1", 0x0, 0x1401, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},   /* GPIO25/17/9/1中断路由 */
    {"entry2", 0x0, 0x1402, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},   /* GPIO26/18/10/2中断路由 */
    {"entry3", 0x0, 0x1403, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},   /* GPIO27/19/11/3中断路由 */
    {"entry4", 0x0, 0x1404, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},   /* GPIO28/20/12/4中断路由 */
    {"entry5", 0x0, 0x1405, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},   /* GPIO29/21/13/5中断路由 */
    {"entry6", 0x0, 0x1406, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},   /* GPIO30/22/14/6中断路由 */
    {"entry7", 0x0, 0x1407, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},   /* GPIO31/23/15/7中断路由 */
    {"entry8", 0x0, 0x1408, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},   /* UART0/Timer0中断路由 */
    {"entry9", 0x0, 0x1409, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},   /* UART1/Timer1中断路由 */
    {"entry10", 0x41, 0x140A, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0}, /* UART2/Timer2中断路由 */
    {"entry11", 0x0, 0x140B, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},  /* SPI0/SPI1中断路由 */
    {"entry12", 0x0, 0x140C, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},  /* SPI2/SPI3中断路由 */
    {"entry13", 0x0, 0x140D, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},  /* I2C0/I2C1中断路由 */
    {"entry14", 0x0, 0x140E, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},  /* I2C2/I2C3中断路由 */
    {"entry15", 0x0, 0x140F, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},  /* CAN0/CAN1中断路由 */
};
#define NODE_IO_INT_REG_SIZE (sizeof(node_io_int_reg) / sizeof(node_io_int_reg[ 0 ]))

/* 扩展IO中断寄存器描述
 * 本组刻意不标 CYCLE_READ：EXT_IOIen/Ibounce 是中断屏蔽与轮转开关，业务在开闭中断源时
 * 会合法地改写它们，基线比对会把正常操作判成位翻转。该组因此只在上电阶段做写回自检。 */
static reg_t ext_io_int_reg[] = {
    /* 扩展IO中断使能寄存器 */
    {"EXT_IOIen[63:0]", 0xffffffffffffffff, 0x1600, 0xFFFFFFFFFFFFFFFF, 64, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOIen[127:64]", 0xffffffffffffffff, 0x1608, 0xFFFFFFFFFFFFFFFF, 64, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOIen[191:128]", 0xffffffffffffffff, 0x1610, 0xFFFFFFFFFFFFFFFF, 64, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOIen[255:192]", 0xffffffffffffffff, 0x1618, 0xFFFFFFFFFFFFFFFF, 64, INIT_VALUE | READ_WRITE, 0},

    /* 扩展IO中断自动轮转使能寄存器 */
    {"EXT_IOIbounce[63:0]", 0xffffffffffffffff, 0x1680, 0xFFFFFFFFFFFFFFFF, 64, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOIbounce[127:64]", 0xffffffffffffffff, 0x1688, 0xFFFFFFFFFFFFFFFF, 64, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOIbounce[191:128]", 0xffffffffffffffff, 0x1690, 0xFFFFFFFFFFFFFFFF, 64, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOIbounce[255:192]", 0xffffffffffffffff, 0x1698, 0xFFFFFFFFFFFFFFFF, 64, INIT_VALUE, 0},

    /* 扩展IO中断状态寄存器 */
    {"EXT_IOIsr[63:0]", 0x0, 0x1700, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},
    {"EXT_IOIsr[127:64]", 0x0, 0x1708, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},
    {"EXT_IOIsr[191:128]", 0x0, 0x1710, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},
    {"EXT_IOIsr[255:192]", 0x0, 0x1718, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},

    /* 各处理器核的扩展IO中断状态寄存器 */
    {"CORE0_EXT_IOIsr[63:0]", 0x0, 0x1800, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},
    {"CORE0_EXT_IOIsr[127:64]", 0x0, 0x1808, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},
    {"CORE0_EXT_IOIsr[191:128]", 0x0, 0x1810, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},
    {"CORE0_EXT_IOIsr[255:192]", 0x0, 0x1818, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},
    {"CORE1_EXT_IOIsr[63:0]", 0x0, 0x1900, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},
    {"CORE1_EXT_IOIsr[127:64]", 0x0, 0x1908, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},
    {"CORE1_EXT_IOIsr[191:128]", 0x0, 0x1910, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},
    {"CORE1_EXT_IOIsr[255:192]", 0x0, 0x1918, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},

    /* 中断引脚路由寄存器,手册默认值0，实际值8 */
    {"EXT_IOImap0", 0x2, 0x14C0, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOImap1", 0x2, 0x14C1, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOImap2", 0x2, 0x14C2, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOImap3", 0x2, 0x14C3, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOImap4", 0x2, 0x14C4, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOImap5", 0x2, 0x14C5, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOImap6", 0x2, 0x14C6, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOImap7", 0x2, 0x14C7, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},

    /* 扩展IO中断触发寄存器 */
    {"EXT_IOI_send", 0x0, 0x1140, 0x00000000000000FF, 8, NO_NEED_DIAG, 0},

    /* 中断目标处理器核路由寄存器 */
    {"EXT_IOImap_Core0", 0x1, 0x1C00, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOImap_Core1", 0x1, 0x1C01, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOImap_Core2", 0x1, 0x1C02, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOImap_Core254", 0x1, 0x1CFE, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0},
    {"EXT_IOImap_Core255", 0x1, 0x1CFF, 0x000000000000000F, 8, INIT_VALUE | READ_WRITE, 0}};
#define EXT_IO_INT_REG_SIZE (sizeof(ext_io_int_reg) / sizeof(ext_io_int_reg[ 0 ]))

static uint64_t bridge_int_ctrl_base(uint64_t ch)
{
    (void)ch;
    return TO_UNCAC(0x10000000);
}

static uint64_t node_io_int_base(uint64_t ch)
{
    (void)ch;
    return TO_UNCAC(0x1fe00000);
}

static uint64_t ext_io_int_base(uint64_t ch)
{
    (void)ch;
    return TO_UNCAC(0x1fe00000);
}

int diag_bridge_int_ctrl_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(bridge_int_ctrl_base(ch), bridge_int_ctrl_reg, BRIDGE_INT_CTRL_REG_SIZE, phase),
                            ERR_BRIDGE_INT_CTRL_REG_INIT_VAL, ERR_BRIDGE_INT_CTRL_REG_WR);
}

int diag_node_io_int_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(node_io_int_base(ch), node_io_int_reg, NODE_IO_INT_REG_SIZE, phase),
                            ERR_NODE_IO_INT_REG_INIT_VAL, ERR_NODE_IO_INT_REG_WR);
}

int diag_ext_io_int_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(ext_io_int_base(ch), ext_io_int_reg, EXT_IO_INT_REG_SIZE, phase),
                            ERR_EXT_IO_INT_REG_INIT_VAL, ERR_EXT_IO_INT_REG_WR);
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_bridge_int_ctrl = GRP("bridge_int_ctrl", BRIDGE_INT_CHANNEL, bridge_int_ctrl_base,
                                                       bridge_int_ctrl_reg, BRIDGE_INT_CTRL_REG_SIZE);
const diag_reg_group_t diag_grp_node_io_int     = GRP("node_io_int", 1, node_io_int_base, node_io_int_reg,
                                                      NODE_IO_INT_REG_SIZE);
const diag_reg_group_t diag_grp_ext_io_int      = GRP("ext_io_int", 1, ext_io_int_base, ext_io_int_reg,
                                                      EXT_IO_INT_REG_SIZE);
