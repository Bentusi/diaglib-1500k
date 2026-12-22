/**************************************************************************************************
 * Filename:   diag_conf_reg.c
 * Purpose:    LS2K1500 配置寄存器描述表（版本/特性/厂商/chipID/PLL/PCIe/SATA/USB PHY 等 44 项）
 *             与配置寄存器诊断的 C 侧封装；表布局与汇编约定的一致性由编译期断言保证。
 * 合同需求:   R2.1 / R2.2：芯片配置寄存器（版本/特性/厂商/PLL/PCIe/SATA/USB PHY 等 44 项）的复位值与读写自检
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "conf_reg.h"
#include <stddef.h>
#include "diag_internal.h"

/*
 * 配置寄存器相关描述。
 * 汇编 src/asm/conf_reg_diag.S 里硬编码了"44 项、每项 104 字节"，此处的编译期断言
 * 保证改表（增删项、改字段顺序）而忘改汇编时直接编译失败，而不是运行期读飞。
 */
conf_reg_t ls2k1500_conf_reg = {
    .version = {
        .name = "version",
        .defaultv = 0x012,
        .addr = 0x1fe00000,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .feature = {
        .name = "feature",
        .defaultv = 0x37f,
        .addr = 0x1fe00008,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .vendor = {
        .name = "vendor",
        .defaultv = 0x6e6f73676e6f6f4c,
        .addr = 0x1fe00010,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .chipID = {
        .name = "chipID",
        .defaultv = 0x0000303035314b32,     /*手册值 0x0000303035314b32 */
        .addr = 0x1fe00020,
        .mask = 0x0000ffffffffffff,
        .need_diag = 1,
    },

    .function = {
        .name = "function",
        .defaultv = 0x3d00ffbbbb001dd0,
        .addr = 0x1fe00180,
        .mask = 0xfffffffffffffff0,
        .need_diag = 1,
    },

    .temp = {
        .name = "temp",
        .defaultv = 0x0,
        .addr = 0x1fe00198,
        .mask = 0x0,
        .need_diag = 0,
    },

    .freq_cfg = {
        .name = "freq_cfg",
        .defaultv = 0xffffffffffffffff,
        .addr = 0x1fe001d0,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .rst_cfg = {
        .name = "rst_cfg",
        .defaultv = 0xffffffffffffffff,
        .addr = 0x1fe001d8,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .route_cfg = {
        .name = "route_cfg",
        .defaultv = 0xf4bf7c400000f0,
        .addr = 0x1fe00400,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .other_cfg = {
        .name = "other_cfg",
        .defaultv = 0x71f200f8880000,
        .addr = 0x1fe00420,
        .mask = 0xf8ff13fcfeffd7f,      /*bit[63-60, 9] */
        .need_diag = 1,
    },

    .fuse0l = {
        .name = "fuse0l",
        .defaultv = 0x0,
        .addr = 0x1fe00460,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .fuse0h = {
        .name = "fuse0h",
        .defaultv = 0x0,
        .addr = 0x1fe00468,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .fuse1l = {
        .name = "fuse1l",
        .defaultv = 0x0,
        .addr = 0x1fe00470,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .fuse1h = {
        .name = "fuse1h",
        .defaultv = 0x0,
        .addr = 0x1fe00478,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .gen_cfg0 = {
        .name = "gen_cfg0",
        .defaultv = 0x70f000f8880000,
        .addr = 0x1fe00420,
        .mask = 0xfffcf0ffffffffff,
        .need_diag = 1,
    },

    .gen_cfg1 = {
        .name = "gen_cfg1",
        .defaultv = 0x10000c010009ccf2,
        .addr = 0x10010430,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .pmux_cfg = {
        .name = "pmux_cfg",
        .defaultv = 0xffffffffffdfffff,
        .addr = 0x10010440,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .usboc_sel = {
        .name = "usboc_sel",
        .defaultv = 0x3e40000,
        .addr = 0x10010448,
        .mask = 0xffffffff,
        .need_diag = 1,
    },

    .otg_pref = {
        .name = "otg_pref",
        .defaultv = 0xe7088837,
        .addr = 0x10010450,
        .mask = 0xffffffff,
        .need_diag = 1,
    },

    .fixaddr_cfg = {
        .name = "fixaddr_cfg",
        .defaultv = 0x1000100410000004,
        .addr = 0x10010460,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    .dmacc_cfg = {
        .name = "dmacc_cfg",
        .defaultv = 0x00000000ffffffff,
        .addr = 0x10010470,
        .mask = 0x00000000ffffffff,
        .need_diag = 1,
    },

    .pll0_cfg = {
        .name = "pll0_cfg",
        .defaultv = 0x00000f840a00080d,
        .addr = 0x10010480,
        .mask = 0x3FFF3FFFFFFF,
        .need_diag = 1,
    },

    .pll1_cfg = {
        .name = "pll1_cfg",
        .defaultv = 0x00070a850f000200,
        .addr = 0x10010490,
        .mask = 0xF3FFF3FFFFFFF,
        .need_diag = 1,
    },

    .pll2_cfg = {
        .name = "pll2_cfg",
        .defaultv = 0x00000e840a050100,
        .addr = 0x100104a0,
        .mask = 0x3FFF3FFFFFFF,
        .need_diag = 1,
    },

    .freqscale_cfg = {
        .name = "freqscale_cfg",
        .defaultv = 0xffffff99ffffff97,
        .addr = 0x100104d0,
        .mask = 0xFFFFFF8707F,
        .need_diag = 1,
    },

    .pcief0_cfg0 = {
        .name = "pcief0_cfg0",
        .defaultv = 0x00011191,
        .addr = 0x10010580,
        .mask = 0x3100F,
        .need_diag = 1,
    },

    .pcief0_cfg1 = {
        .name = "pcief0_cfg1",
        .defaultv = 0x0000000208060701,
        .addr = 0x10010588,
        .mask = 0xFDF07FC3,
        .need_diag = 1,
    },

    .pcief0_phy = {
        .name = "pcief0_phy",
        .defaultv = 0x130000dd00000008,
        .addr = 0x10010590,
        .mask = 0xF0FFFFFFFFFFFFF,
        .need_diag = 1,
    },

    .pcieg0_cfg0 = {
        .name = "pcieg0_cfg0",
        .defaultv = 0x00000191,
        .addr = 0x100105e0,
        .mask = 0x21000,
        .need_diag = 1,
    },

    .pcieg0_cfg1 = {
        .name = "pcieg0_cfg1",
        .defaultv = 0x000000000c000000,
        .addr = 0x100105e8,
        .mask = 0xFDF00000,
        .need_diag = 1,
    },

    .pcieg0_phy = {
        .name = "pcieg0_phy",
        .defaultv = 0x30000dd00000008,
        .addr = 0x100105f0,
        .mask = 0xF0FFFFFFFFFFFFF,
        .need_diag = 1,
    },

    .pcie_route = {
        .name = "pcie_route",
        .defaultv = 0x0,
        .addr = 0x10010638,
        .mask = 0x1FFF,
        .need_diag = 1,
    },

    .pad_cfg = {
        .name = "pad_cfg",
        .defaultv = 0x000000003c8dd001,
        .addr = 0x100106e0,
        .mask = 0xFFFFFFFF7FFFFFFF,
        .need_diag = 1,
    },

    .compensation = {
        .name = "compensation",
        .defaultv = 0x0,
        .addr = 0x100106e8,
        .mask = 0x0,            /* mask为0不诊断 */
        .need_diag = 1,
    },

    .sata_phy = {
        .name = "sata_phy",
        .defaultv = 0x200000000011f453,
        .addr = 0x10010740,
        .mask = 0xC0000000000FFFFF,
        .need_diag = 1,
    },

    .sata_phy_in = {
        .name = "sata_phy_in",
        .defaultv = 0x1100000000000000,
        .addr = 0x10010748,
        .mask = 0xef0fffffffffffff,
        .need_diag = 1,
    },

    .sata_phy_pll = {
        .name = "sata_phy_pll",
        .defaultv = 0x0000000000f00000,
        .addr = 0x10010750,
        .mask = 0xFFFFFF,
        .need_diag = 1,
    },

    .usb_phy0 = {
        .name = "usb_phy0",
        .defaultv = 0x0,
        .addr = 0x10010868,
        .mask = 0x1FFFFFFFFFFFFFFF,
        .need_diag = 1,
    },

    .usb_phy1 = {
        .name = "usb_phy1",
        .defaultv = 0x2ac000301c0c8000,
        .addr = 0x10010870,
        .mask = 0xF001FCFFFFFFFFFF,
        .need_diag = 1,
    },

    .usb_phy2 = {
        .name = "usb_phy2",
        .defaultv = 0x000000301c0c8000,
        .addr = 0x10010878,
        .mask = 0xF001FCFFFFFFFFFF,
        .need_diag = 1,
    },

    .usb_phy3 = {
        .name = "usb_phy3",
        .defaultv = 0x000000301c0c8000,
        .addr = 0x10010880,
        .mask = 0xF001FCFFFFFFFFFF,
        .need_diag = 1,
    },

    .usb_phy4 = {
        .name = "usb_phy4",
        .defaultv = 0x000000301c0c8000,
        .addr = 0x10010888,
        .mask = 0xF001FCFFFFFFFFFF,
        .need_diag = 1,
    },

    .usb_phy5 = {
        .name = "usb_phy5",
        .defaultv = 0x000000301c0c8000,
        .addr = 0x10010890,
        .mask = 0xF001FCFFFFFFFFFF,
        .need_diag = 1,
    },

    .usb_cfg = {
        .name = "usb_cfg",
        .defaultv = 0x0000000000000040,
        .addr = 0x100108b8,
        .mask = 0x1FFF,
        .need_diag = 1,
    }
};

/* ---- 与 conf_reg_diag.S 的约定自检 ---- */
/* 汇编里硬编码：项数 44、每项 104 字节、字段偏移 name=0/defaultv=64/addr=72/mask=80/need_diag=88 */
typedef char diag_conf_item_size_check[(sizeof(conf_reg_item_t) == CONF_REG_ITEM_SIZE) ? 1 : -1];
typedef char diag_conf_item_count_check[(sizeof(ls2k1500_conf_reg) == (CONF_REG_ITEM_COUNT * CONF_REG_ITEM_SIZE)) ? 1 : -1];
typedef char diag_conf_off_defaultv_check[(offsetof(conf_reg_item_t, defaultv) == 64) ? 1 : -1];
typedef char diag_conf_off_addr_check[(offsetof(conf_reg_item_t, addr) == 72) ? 1 : -1];
typedef char diag_conf_off_mask_check[(offsetof(conf_reg_item_t, mask) == 80) ? 1 : -1];
typedef char diag_conf_off_need_check[(offsetof(conf_reg_item_t, need_diag) == 88) ? 1 : -1];
