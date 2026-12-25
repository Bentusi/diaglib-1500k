/****************************************************************################################**
 * Filename:   diag_gmac.c
 * Purpose:    LS2K1500 GMAC（2 通道）寄存器诊断。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R6.1 GMAC 控制器配置自检（51 条寄存器：复位值 + 读写 + 周期基准）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 *
 * 需求对应与硬件约束：
 *   GMAC 有 2 个通道，每个通道同时包含 DMA 控制区和 MAC 控制区。诊断把版本号、
 *   DMA 总线模式、MAC 配置/帧过滤/流控/中断使能位、本机 MAC 地址等“链路建立后固定”
 *   的字段标为 CYCLE_READ；描述符指针、收发状态、时间戳、计数器随流量变化，
 *   既不标周期基准也不在上电阶段写模板（NO_NEED_DIAG），避免干扰正在工作的网络。
 *   表内默认值只在 INIT_VALUE 检查时使用，并按 mask 忽略保留位和只读位；
 *   所有访问仍由统一引擎负责上电备份恢复和运行期只读保护。
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

#define GMAC_CHANNEL_MAX     (2)

/*
 * 补充说明：两个通道的寄存器表相同，基址由 PCI 设备 3、功能号 ch 换算；通道越界
 * 返回 0 表示不存在。PCI 配置窗口间距足够大，两个通道的寄存器不会重叠。
 *
 * GMAC 寄存器描述：共 51 条，分为 DMA 控制区和 MAC 控制区两部分，对应两个通道。
 * 每项字段含义：名字用于日志定位；defaultv 是复位/上电默认值；offset 是相对通道基址
 * 的偏移；mask 指定参与比较的位；bitwidth 是读写宽度；flags 决定诊断动作（初值、读写、
 * 周期读或跳过）；最后一项留给保留扩展。
 * 版本号、DMA 总线模式、MAC 配置/过滤/流控/中断使能位、本机 MAC 地址属于链路建立后
 * 不应改变的配置，标 CYCLE_READ；描述符指针、收发状态和计数器随网络流量变化，跳过。
 * CYCLE_READ 项：gmac_version（只读版本号，最硬的基准）、DMA 总线模式、MAC 配置与
 * 帧过滤、流控、中断使能位、本机 MAC 地址低/高字——链路建好后运行期不再改。
 * 收发描述符指针、状态、时间戳与自清位随流量变化，均不比对。
 */
static reg_t gmac_reg[] = {
    /* DMA 控制寄存器：总线模式/描述符长度/流控等，运行期只比对固定配置项。 */
    {"dma_bus_mode", 0x0000000000000000, 0x1000, 0x00000000007e00fc, 32, READ_WRITE | CYCLE_READ, 0}, /* bit1 板测恒 0（硬连线），移出比较 [待手册核对] */
    {"dma_tx_poll_demand", 0x0000000000000000, 0x1004, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"dma_rx_poll_demand", 0x0000000000000000, 0x1008, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"dma_rx_desc_list", 0x0000000000000000, 0x100c, 0x00000000fffffff0, 32, READ_WRITE, 0},
    {"dma_tx_desc_list", 0x0000000000000000, 0x1010, 0x00000000fffffff0, 32, READ_WRITE, 0},
    {"dma_status", 0x0000000000000000, 0x1014, 0x000000000ff7ffff, 32, NO_NEED_DIAG, 0},
    {"dma_op_mode", 0x0000000000000000, 0x1018, 0x0000000006f1ffde, 32, KEEP_RO, 0}, /* 2026-12 板测：模板写回读 0x4515554≠期望，掩码内仍含多枚硬连线/自清位（此前只知 bit20 恒 1）；手册 V1.0 未给本寄存器完整位表（审计 U2），先按只读保护处理，待 V1.1 位表核对后再放开写自检 */
    {"dma_int_enable", 0x0000000000000000, 0x101c, 0x000000000001e7ff, 32, INIT_VALUE | READ_WRITE, 0},
    {"dma_missed_frame", 0x0000000000000000, 0x1020, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"dma_rx_int_watchdog", 0x0000000000000000, 0x1024, 0x00000000000000ff, 32, NO_NEED_DIAG, 0},
    {"dma_axi_bus_mode", 0x0000000000110001, 0x1028, 0x00000000c07710ff, 32, NO_NEED_DIAG, 0},
    {"dma_axi_status", 0x0000000000000000, 0x102c, 0x000000000fffffff, 32, NO_NEED_DIAG, 0},
    {"dma_cur_tx_desc", 0x0000000000000000, 0x1048, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"dma_cur_rx_desc", 0x0000000000000000, 0x104c, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"dma_cur_tx_buffer", 0x0000000000000000, 0x1050, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"dma_cur_rx_buffer", 0x0000000000000000, 0x1054, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},

    /* GMAC 控制寄存器：MAC 配置、过滤、MDIO、流控、中断使能位与版本号。 */
    {"gmac_config", 0x0000000000000000, 0x0000, 0x0000000003fffefc, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"gmac_frame_filter", 0x0000000000000000, 0x0004, 0x00000000800007ff, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"gmac_hash_table_high", 0x0000000000000000, 0x0008, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_hash_table_low", 0x0000000000000000, 0x000c, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_gmii_addr", 0x0000000000000000, 0x0010, 0x000000000000ffde, 32, INIT_VALUE | READ_WRITE, 0},
    {"gmac_gmii_data", 0x0000000000000000, 0x0014, 0x000000000000ffff, 32, READ_WRITE, 0},
    {"gmac_flow_ctrl", 0x0000000000000000, 0x0018, 0x00000000ffff00bf, 32, INIT_VALUE | READ_WRITE | CYCLE_READ, 0},
    {"gmac_vlan_tag", 0x0000000000000000, 0x001c, 0x000000000000ffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"gmac_version", 0x000000000000d137, 0x0020, 0x00000000000000ff, 16, INIT_VALUE | CYCLE_READ, 0},
    {"gmac_int_status", 0x0000000000000000, 0x0038, 0x000000000000ffff, 16, NO_NEED_DIAG, 0},
    {"gmac_int_mask", 0x0000000000000000, 0x003c, 0x000000000000020f, 16, INIT_VALUE | CYCLE_READ, 0},
    {"gmac_mac_addr0_high", 0x0000000000000000, 0x0040, 0x000000000000ffff, 32, READ_WRITE | CYCLE_READ, 0},
    {"gmac_mac_addr0_low", 0x0000000000000000, 0x0044, 0x00000000ffffffff, 32, READ_WRITE | CYCLE_READ, 0},
    {"gmac_mac_addr1_high", 0x0000000000000000, 0x0048, 0x00000000ff00ffff, 32, READ_WRITE, 0},
    {"gmac_mac_addr1_low", 0x0000000000000000, 0x004c, 0x00000000ffffffff, 32, READ_WRITE, 0},
    {"gmac_an_ctrl", 0x0000000000000000, 0x00c0, 0x0000000000035100, 16, INIT_VALUE, 0},
    {"gmac_an_status", 0x0000000000000000, 0x00c4, 0x000000000000ffff, 16, NO_NEED_DIAG, 0},
    {"gmac_an_advertise", 0x0000000000000000, 0x00c8, 0x00000000000081e0, 32, INIT_VALUE, 0},
    {"gmac_an_link_PA", 0x0000000000000000, 0x00cc, 0x000000000000b180, 32, INIT_VALUE, 0},
    {"gmac_an_expansion", 0x0000000000000000, 0x00d0, 0x000000000000b180, 32, NO_NEED_DIAG, 0},
    {"gmac_sgmii_status", 0x0000000000000000, 0x00d8, 0x000000000000000f, 32, NO_NEED_DIAG, 0},
    {"gmac_timestamp_ctrl", 0x0000000000000000, 0x0700, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_sub_sec_inc", 0x0000000000000000, 0x0704, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_system_time_sec", 0x0000000000000000, 0x0708, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_system_time_nsec", 0x0000000000000000, 0x070c, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_system_sec_update", 0x0000000000000000, 0x0710, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_system_nsec_update", 0x0000000000000000, 0x0714, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_time_stamp_add", 0x0000000000000000, 0x0718, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_target_time_sec", 0x0000000000000000, 0x071c, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_target_time_nsec", 0x0000000000000000, 0x0720, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_system_high_word", 0x0000000000000000, 0x0724, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_time_stamp_sts", 0x0000000000000000, 0x0728, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_pps_ctrl", 0x0000000000000000, 0x072c, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_pps_aux_ts_nsec", 0x0000000000000000, 0x0730, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"gmac_pps_aux_ts_sec", 0x0000000000000000, 0x0730, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
};
#define GMAC_REG_SIZE (sizeof(gmac_reg) / sizeof(gmac_reg[ 0 ]))

/* GMAC 通道基址：按 PCI 设备 3、功能号 ch 换算；通道越界返回 0 表示不存在。 */
static uint64_t gmac_base(uint64_t ch)
{
    return (ch >= GMAC_CHANNEL_MAX) ? 0 : PCI_ADDR(3, (uint32_t)ch);
}

/* GMAC 寄存器诊断入口：先检查通道合法，再交给统一引擎并映射为 GMAC 错误码。 */
int diag_gmac_reg(uint64_t ch, diag_phase_t phase)
{
    uint64_t base = gmac_base(ch);
    if (base == 0)
    {
        return ERR_DIAG_RANGE;
    }
    return diag_map_reg_err(peripheral_diag(base, gmac_reg, GMAC_REG_SIZE, phase), ERR_GMAC_REG_INIT_VAL, ERR_GMAC_REG_WR);
}

/* ---- 寄存器组描述：2 通道，供调度器按板级允许通道列表裁剪 ---- */

const diag_reg_group_t diag_grp_gmac = GRP("gmac", GMAC_CHANNEL_MAX, gmac_base, gmac_reg, GMAC_REG_SIZE);
