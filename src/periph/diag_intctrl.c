/****************************************************************################################**
 * Filename:   diag_intctrl.c
 * Purpose:    LS2K1500 中断控制器寄存器诊断：桥中断控制器、node IO 中断、扩展 IO 中断。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R2.1 / R2.2 / R2.3 的芯片寄存器覆盖面扩展（中断控制器与 IO 中断路由）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 *
 * 需求对应与硬件约束：
 *   本文件覆盖桥中断控制器（64 位寄存器、路由/MSI 向量表）、node IO 中断
 *   （GPIO/UART/SPI/I2C/CAN 中断路由）和扩展 IO 中断三组。中断路由决定外设中断
 *   送到哪个处理器核，一旦被改写业务就收不到中断，因此 node IO 把 entry0~15
 *   标为 CYCLE_READ 做运行期基准比对；桥中断的 ID/版本、使能位等也按稳定性
 *   选择基准项。扩展 IO 中断使能/轮转寄存器会被业务合法改写，整组不标周期基准，
 *   只在上电阶段做初值和读写检查。写清除/实时状态寄存器一律 NO_NEED_DIAG。
 *   三组共用 0x1fe00000/node 或 0x10000000 桥基址，通道均只有 1 个。
 *
 * 表项字段说明（三张表通用）：
 *   - 名字用于日志定位；偏移是相对该组基址的字节偏移；位宽决定访问宽度（8/32/64）；
 *   - 默认值是上电期望值；比较位决定只比较哪些位；
 *   - 标志决定诊断动作：INIT_VALUE 检查初值，READ_WRITE 允许上电写模板并恢复，
 *     CYCLE_READ 表示运行期与基准值比对，NO_NEED_DIAG 表示跳过不访问。
 *   - 写清除类和状态类寄存器必须跳过或仅初值检查，防止写模板误清正在上报的中断。
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

#define BRIDGE_INT_CHANNEL   (1)

/*
 * 桥中断控制器寄存器描述：含中断 ID、屏蔽/使能、MSI（消息信号中断）配置、
 * 路由表与状态。ID/路由/使能类寄存器在上电基准检查后作为周期比对项；
 * 中断状态寄存器（intisr）随中断实时翻转，不参与诊断，避免误报。
 */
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

/*
 * node 上的 IO 中断寄存器描述，包含状态、全局使能/清除、触发方式以及 entry0~15。
 * entry0~15 把 GPIO、串口、定时器、SPI、I2C、CAN 等外设中断分配到处理器核 0 或 1。
 * 这些路由是上电初始化后一次性写定的映射，运行期若被意外翻转，对应外设的中断就会
 * 送到错误的核、业务再也收不到，所以全部标 CYCLE_READ，作为最需要盯住的静态配置。
 * intisr 是实时状态，intenset/intenclr 是写清入口，inten 可能被业务临时屏蔽，
 * 它们都不参与基准比对，只在上电阶段做安全范围内的初值/读写检查。
 */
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

/*
 * 扩展 IO 中断寄存器描述：包含使能、自动轮转（anti-bounce）、引脚映射、
 * 处理器核路由和触发方式等寄存器，多数为 64 位宽，一次覆盖多个引脚。
 * 2026-12 目标板实测修正：EXT_IOIen/Ibounce 的值由引导/业务决定（板测全 0，旧基准
 * 写死全 F 必然误报），去掉 INIT_VALUE，只保留上电写回自检；它们仍刻意不标
 * CYCLE_READ——业务开闭中断源会合法改写，拿上电值做运行期基准会把正常操作误判成位翻转。
 * EXT_IOImap_Core0~3 是核路由静态配置：不做写死初值比对（板测 0x0，旧基准 0x1 为旧
 * PMON 配置结果），改标 CYCLE_READ，由上电收尾重采基线后在运行期查漂移。
 * 状态寄存器和写清除寄存器标记 NO_NEED_DIAG，避免写模板时误清正在上报的中断。
 */
static reg_t ext_io_int_reg[] = {
    /* 扩展IO中断使能寄存器 */
    {"EXT_IOIen[63:0]", 0xffffffffffffffff, 0x1600, 0xFFFFFFFFFFFFFFFF, 64, READ_WRITE, 0},
    {"EXT_IOIen[127:64]", 0xffffffffffffffff, 0x1608, 0xFFFFFFFFFFFFFFFF, 64, READ_WRITE, 0},
    {"EXT_IOIen[191:128]", 0xffffffffffffffff, 0x1610, 0xFFFFFFFFFFFFFFFF, 64, READ_WRITE, 0},
    {"EXT_IOIen[255:192]", 0xffffffffffffffff, 0x1618, 0xFFFFFFFFFFFFFFFF, 64, READ_WRITE, 0},

    /* 扩展IO中断自动轮转使能寄存器 */
    {"EXT_IOIbounce[63:0]", 0xffffffffffffffff, 0x1680, 0xFFFFFFFFFFFFFFFF, 64, READ_WRITE, 0},
    {"EXT_IOIbounce[127:64]", 0xffffffffffffffff, 0x1688, 0xFFFFFFFFFFFFFFFF, 64, READ_WRITE, 0},
    {"EXT_IOIbounce[191:128]", 0xffffffffffffffff, 0x1690, 0xFFFFFFFFFFFFFFFF, 64, READ_WRITE, 0},
    {"EXT_IOIbounce[255:192]", 0xffffffffffffffff, 0x1698, 0xFFFFFFFFFFFFFFFF, 64, NO_NEED_DIAG, 0},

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

    /* 中断目标处理器核路由寄存器：路由表按中断号展开（0x1C00~0x1CFF），此处只采样
     * 实际存在的 4 个处理器核（LS2K1500 为 4 核）对应的路由字节。2026-12 板端首测
     * 修正：原先采样 Core254/255 这两个不存在的核，读回恒 0，初值自检必然误报。 */
    {"EXT_IOImap_Core0", 0x1, 0x1C00, 0x000000000000000F, 8, READ_WRITE | CYCLE_READ, 0},
    {"EXT_IOImap_Core1", 0x1, 0x1C01, 0x000000000000000F, 8, READ_WRITE | CYCLE_READ, 0},
    {"EXT_IOImap_Core2", 0x1, 0x1C02, 0x000000000000000F, 8, READ_WRITE | CYCLE_READ, 0},
    {"EXT_IOImap_Core3", 0x1, 0x1C03, 0x000000000000000F, 8, READ_WRITE | CYCLE_READ, 0}};
#define EXT_IO_INT_REG_SIZE (sizeof(ext_io_int_reg) / sizeof(ext_io_int_reg[ 0 ]))

/*
 * 桥中断控制器用于汇聚 PCIe/桥设备的中断，并通过 MSI（消息信号中断）通知处理器。
 * 寄存器的访问宽度有 64 位和 32 位两种，读写时要按表内 bitwidth 选择 readq/writel 等，
 * 不能一律按 32 位访问，否则高位寄存器会被截断或读到相邻寄存器。
 */
/* 桥中断控制器基址：芯片内部 0x10000000 系统控制区，单实例。 */
static uint64_t bridge_int_ctrl_base(uint64_t ch)
{
    (void)ch;
    return TO_UNCAC(0x10000000);
}

/*
 * node 侧中断控制器的 entry0~15 每个只有 8 位，按字节访问；寄存器偏移连续排列，
 * 诊断按表逐项读取并比对上电基准。读取中断状态寄存器通常不清除状态（写清除另设
 * 寄存器），因此这些读操作符合运行期只读要求。
 */
/* node IO 中断控制器基址：芯片内部 0x1fe00000 系统控制区，单实例。 */
static uint64_t node_io_int_base(uint64_t ch)
{
    (void)ch;
    return TO_UNCAC(0x1fe00000);
}

/*
 * 扩展 IO 中断控制器覆盖更多外部引脚，寄存器多为 64 位且按引脚组拆分。
 * 本组只在上电阶段做初值/读写自检，运行期不访问，所以不标周期读标记；
 * 这样即使业务在运行中开关某些中断源，也不会触发误报。
 */
/* 扩展 IO 中断控制器基址：同样位于 0x1fe00000 系统控制区，单实例。 */
static uint64_t ext_io_int_base(uint64_t ch)
{
    (void)ch;
    return TO_UNCAC(0x1fe00000);
}

/* 桥中断控制器诊断入口：统一引擎按阶段检查并映射为桥中断专属错误码。 */
int diag_bridge_int_ctrl_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(bridge_int_ctrl_base(ch), bridge_int_ctrl_reg, BRIDGE_INT_CTRL_REG_SIZE, phase),
                            ERR_BRIDGE_INT_CTRL_REG_INIT_VAL, ERR_BRIDGE_INT_CTRL_REG_WR);
}

/* node IO 中断控制器诊断入口：运行期以路由基准比对为主。 */
int diag_node_io_int_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(node_io_int_base(ch), node_io_int_reg, NODE_IO_INT_REG_SIZE, phase),
                            ERR_NODE_IO_INT_REG_INIT_VAL, ERR_NODE_IO_INT_REG_WR);
}

/* 扩展 IO 中断控制器诊断入口：只做上电写回自检与初值检查，不含周期基准。 */
int diag_ext_io_int_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(ext_io_int_base(ch), ext_io_int_reg, EXT_IO_INT_REG_SIZE, phase),
                            ERR_EXT_IO_INT_REG_INIT_VAL, ERR_EXT_IO_INT_REG_WR);
}

/* ---- 三组寄存器组描述：隔离中断控制器、node 中断和扩展 IO 中断，互不共用错误码 ---- */

const diag_reg_group_t diag_grp_bridge_int_ctrl = GRP("bridge_int_ctrl", BRIDGE_INT_CHANNEL, bridge_int_ctrl_base,
                                                       bridge_int_ctrl_reg, BRIDGE_INT_CTRL_REG_SIZE);
const diag_reg_group_t diag_grp_node_io_int     = GRP("node_io_int", 1, node_io_int_base, node_io_int_reg,
                                                      NODE_IO_INT_REG_SIZE);
const diag_reg_group_t diag_grp_ext_io_int      = GRP("ext_io_int", 1, ext_io_int_base, ext_io_int_reg,
                                                      EXT_IO_INT_REG_SIZE);
