/****************************************************************################################**
 * Filename:   diag_spi.c
 * Purpose:    LS2K1500 SPI 控制器（4 通道）寄存器诊断。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R7.1 SPI 控制器配置自检 + R7.2 控制器自身状态（SPSR 只读忙/错误位，由功能级事务证明其有效）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 *
 * 需求对应与硬件约束：
 *   4 个 SPI 通道中通道 0 在内部地址区、其余走南桥 PCI 窗口，基址函数按通道号
 *   分支并返回 0 表示非法。SPCR/SPER/SFC 参数与定时寄存器是初始化后固定的配置，
 *   标为 CYCLE_READ 做运行期基准；CTRL/CMD/BUF 在每次传输中变化，不参与基准；
 *   SPSR 的忙/错误位由功能级 SPI NOR 事务诊断间接证明其有效，这里只做初值与
 *   只读检查。SPCR 默认值按“引导已使能控制器（SPE）”填写，与功能级前提一致。
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

#define SPI_CHANNEL_MAX      (4)

/* spi寄存器描述
 * CYCLE_READ 只标"上电配好、运行期不再改"的控制/时序类寄存器：
 *   SPCR 的 SPIE(bit5) 与 SPSR 的忙标志都不在比较范围内，或整条不标，
 *   CTRL/CMD/BUF 在每次传输中都会变，属易失项，不做基准比对。 */
/* SPCR 的 INIT_VALUE 基准取"引导已使能该控制器"之后的值（bit6=SPE 已置起，位序 [待手册核对]）：
 * 外挂 NOR 的通道必然是被 bootloader 起过的，否则功能级 SPI NOR 诊断会按"板级前提未满足"跳过。 */
static reg_t spi_reg[] = {
    {"SPCR", 0x0000000000000050, 0x00, 0x00000000000000DF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"SPSR", 0x0000000000000005, 0x01, 0x000000000000000F, 8, INIT_VALUE | READ_ONLY, 0},
    {"Tx/RxFIFO", 0x0000000000000000, 0x02, 0x00000000000000FF, 8, NO_NEED_DIAG, 0},
    {"SPER", 0x0000000000000000, 0x03, 0x00000000000000C7, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"SFC_PARAM", 0x0000000000000027, 0x04, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"SFC_SOFTCS", 0x0000000000000000, 0x05, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"SFC_TIMING", 0x0000000000000003, 0x06, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"CTRL", 0x0000000000000000, 0x08, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE, 0},
    {"CMD", 0x0000000000000000, 0x09, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE, 0},
    {"BUF0", 0x0000000000000000, 0x0A, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"BUF1", 0x0000000000000000, 0x0B, 0x00000000000000FF, 8, INIT_VALUE, 0},
    {"TIMER0", 0x0000000000000000, 0x0C, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"TIMER1", 0x0000000000000000, 0x0D, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"TIMER2", 0x0000000000000000, 0x0E, 0x00000000000000FF, 8, INIT_VALUE | READ_WRITE | CYCLE_READ, 0}};
#define SPI_REG_SIZE (sizeof(spi_reg) / sizeof(spi_reg[ 0 ]))

/* SPI 通道基址：通道 0 内部地址，1~3 为不同 PCI 设备/功能窗口；越界返回 0。 */
static uint64_t spi_base(uint64_t ch)
{
    switch (ch)
    {
        case 0: return TO_UNCAC(0x1fe001f0);
        case 1: return PCI_ADDR(23, 0);
        case 2: return PCI_ADDR(7, 1);
        case 3: return PCI_ADDR(22, 0);
        default: return 0;
    }
}

/* SPI 寄存器诊断入口：通道非法报 ERR_SPI_PARAMETER，否则执行整表诊断并映射错误码。 */
int diag_spi_reg(uint64_t ch, diag_phase_t phase)
{
    uint64_t base = spi_base(ch);
    if (base == 0)
    {
        return ERR_SPI_PARAMETER;
    }
    return diag_map_reg_err(peripheral_diag(base, spi_reg, SPI_REG_SIZE, phase), ERR_SPI_REG_INIT_VAL, ERR_SPI_REG_WR);
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_spi = GRP("spi", SPI_CHANNEL_MAX, spi_base, spi_reg, SPI_REG_SIZE);
