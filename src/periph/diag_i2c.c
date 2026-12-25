/****************************************************************################################**
 * Filename:   diag_i2c.c
 * Purpose:    LS2K1500 I2C 控制器（4 通道）寄存器诊断。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R9.1 I2C 控制器配置自检（4 总线；CTR 基准含使能位，与 R9.2 前提判定同源）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 *
 * 需求对应与硬件约束：
 *   4 条总线中前两条在芯片内部地址区，后两条通过南桥 PCI 窗口访问；基址函数按
 *   通道号区分这两类地址。分频、控制、从机地址寄存器初始化后固定，纳入运行期
 *   基准；TXR/RXR/CR/SR 偏移存在读写别名且随传输变化，不参与基准比对。
 *   CTR 基准包含使能位，与 R9.2 功能探测里“使能位为 0 则跳过”的前提判定保持同源。
 *   上电阶段仍由统一引擎做写模板并恢复原值，运行阶段只读比对。
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

#define I2C_CHANNEL_MAX      (4)

/* I2C寄存器描述
 * CYCLE_READ 项：分频预置 PRERlo/PRERhi、控制 CTR、从机地址 SLV_CTRL —— 初始化后固定。
 * TXR/RXR/CR/SR 在每次传输中变化（且 0x03、0x04 是读写别名偏移），不做基准比对。
 * 2026-12 目标板实测修正：PRER 分频与 CTR 是引导/业务软件状态，不是芯片复位值——
 * 板测 PRERlo=0x53、PRERhi=0x07（引导配过分频）、bus0 CTR=0xA0（EN|Slave_mode，被
 * 固件用作从机）、bus1~3 CTR=0x20（Slave_mode 位残留）。写死初值比对在这些环境必然
 * 误报，故 PRER/CTR 去掉 INIT_VALUE，改由上电收尾重采的 CYCLE_READ 基线保证漂移可查；
 * 功能级主机探测仍按"CTR 使能位为 0 / 从机模式 → 板级前提未满足，跳过"处理。
 * 位序已按《龙芯2K1500处理器用户手册 V1.0》§16.4.3 核对：bit7=EN（模块工作使能）、
 * bit6=IEN（中断使能）、bit5=Slave_mode、bit4:0 保留。 */
static reg_t i2c_reg[] = {
    {"PRERlo", 0x00000000000000ff, 0x00, 0x00000000000000FF, 8, READ_WRITE | CYCLE_READ, 0},
    {"PRERhi", 0x00000000000000ff, 0x01, 0x00000000000000FF, 8, READ_WRITE | CYCLE_READ, 0},
    {"CTR", 0x0000000000000080, 0x02, 0x00000000000000FF, 8, READ_WRITE | CYCLE_READ, 0},
    {"TXR", 0x0000000000000000, 0x03, 0x00000000000000FF, 8, NO_NEED_DIAG, 0},
    {"RXR", 0x0000000000000000, 0x03, 0x00000000000000FF, 8, NO_NEED_DIAG, 0},
    {"CR", 0x0000000000000000, 0x04, 0x00000000000000FF, 8, NO_NEED_DIAG, 0},
    {"SR", 0x0000000000000000, 0x04, 0x00000000000000FF, 8, NO_NEED_DIAG, 0},
    {"SLV_CTRL", 0x0000000000000000, 0x07, 0x00000000000000FF, 8, CYCLE_READ, 0}};
#define I2C_REG_SIZE (sizeof(i2c_reg) / sizeof(i2c_reg[ 0 ]))

/* I2C 通道基址：通道 0/1 在内部 0x1fe00120 起每 16 字节一组，通道 2/3 走南桥 PCI 窗口。 */
static uint64_t i2c_base(uint64_t ch)
{
    if (ch >= I2C_CHANNEL_MAX)
        return 0;
    return (ch < 2) ? TO_UNCAC(0x1fe00120 + ch * 0x10) : TO_UNCAC(PCI_ADDR(2, 0) | (1ULL << 16) | ((ch % 2) << 8));
}

/* I2C 寄存器诊断入口：通道越界返回 ERR_DIAG_RANGE，否则交给统一引擎并映射错误码。 */
int diag_i2c_reg(uint64_t ch, diag_phase_t phase)
{
    uint64_t base = i2c_base(ch);
    if (base == 0)
    {
        return ERR_DIAG_RANGE;
    }
    return diag_map_reg_err(peripheral_diag(base, i2c_reg, I2C_REG_SIZE, phase), ERR_I2C_REG_INIT_VAL, ERR_I2C_REG_WR);
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_i2c = GRP("i2c", I2C_CHANNEL_MAX, i2c_base, i2c_reg, I2C_REG_SIZE);
