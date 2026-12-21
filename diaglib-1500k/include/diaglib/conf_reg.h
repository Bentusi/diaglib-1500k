#ifndef __CONF_REG_H__
#define __CONF_REG_H__

/**************************************************************************************************
 * Filename:   conf_reg.h
 * Purpose:    LS2K1500 芯片配置寄存器（CPUDIV/ Fuse / PLL / PHY 等）描述与诊断入口。
 **************************************************************************************************/

#include <stdint.h>

/* 配置寄存器项数，必须与 src/asm/conf_reg_diag.S 中的 t5=44 一致 */
#define CONF_REG_ITEM_COUNT (44)

/* 单项字节步长，必须与 conf_reg_diag.S 中的 REG_SIZE 一致 */
#define CONF_REG_ITEM_SIZE (104)

typedef struct
{
    char     name[64];   /* 寄存器名，供诊断失败时打印 */
    uint64_t defaultv;   /* 期望值（__update_conf_reg 会在上电阶段用实测值覆盖，形成基线） */
    uint64_t addr;       /* 物理偏移地址（访问时 OR 上 TO_UNCAC 段基址） */
    uint64_t mask;       /* 参与比较的位；mask=0 表示只读取不比较 */
    uint64_t need_diag;  /* 0=不诊断该项 */
    uint64_t value;      /* 最近一次实测值（诊断项保留，不参与比较） */
} conf_reg_item_t;

/*
 * 44 项配置寄存器的聚合体。
 * 汇编 conf_reg_diag.S 是按"基址 + i*104"线性扫描它的，
 * 因此这里的成员顺序就是内存顺序，增删/调序必须同步改汇编里的 44。
 */
typedef struct
{
    conf_reg_item_t version;       /* 版本寄存器 */
    conf_reg_item_t feature;       /* 芯片特性寄存器 */
    conf_reg_item_t vendor;        /* 厂商名称 */
    conf_reg_item_t chipID;        /* 芯片名称 */
    conf_reg_item_t function;      /* 功能设置寄存器 */
    conf_reg_item_t temp;          /* 温度采样寄存器 */
    conf_reg_item_t freq_cfg;      /* 分频设置寄存器 */
    conf_reg_item_t rst_cfg;       /* 复位控制寄存器 */
    conf_reg_item_t route_cfg;     /* 路由设置寄存器 */
    conf_reg_item_t other_cfg;     /* 其他功能设置寄存器 */
    conf_reg_item_t fuse0l;        /* fuse0 观测寄存器 */
    conf_reg_item_t fuse0h;        /* fuse0 观测寄存器 */
    conf_reg_item_t fuse1l;        /* fuse1 观测寄存器 */
    conf_reg_item_t fuse1h;        /* fuse1 观测寄存器 */
    conf_reg_item_t gen_cfg0;      /* 通用配置寄存器 0 */
    conf_reg_item_t gen_cfg1;      /* 通用配置寄存器 1 */
    conf_reg_item_t pmux_cfg;      /* 引脚复用配置寄存器 */
    conf_reg_item_t usboc_sel;     /* USB OC 选择配置 */
    conf_reg_item_t otg_pref;      /* OTG 预取配置值 */
    conf_reg_item_t fixaddr_cfg;   /* 固定地址配置 */
    conf_reg_item_t dmacc_cfg;     /* DMA 一致性配置寄存器 */
    conf_reg_item_t pll0_cfg;      /* PLL0 配置寄存器 */
    conf_reg_item_t pll1_cfg;      /* PLL1 配置寄存器 */
    conf_reg_item_t pll2_cfg;      /* PLL2 配置寄存器 */
    conf_reg_item_t freqscale_cfg; /* FREQSCALE 配置寄存器 */
    conf_reg_item_t pcief0_cfg0;   /* PCIE_F0 配置寄存器 0 */
    conf_reg_item_t pcief0_cfg1;   /* PCIE_F0 配置寄存器 1 */
    conf_reg_item_t pcief0_phy;    /* PCIE_F0 PHY 配置寄存器 */
    conf_reg_item_t pcieg0_cfg0;   /* PCIE_G0 配置寄存器 0 */
    conf_reg_item_t pcieg0_cfg1;   /* PCIE_G0 配置寄存器 1 */
    conf_reg_item_t pcieg0_phy;    /* PCIE_G0 PHY 配置寄存器 */
    conf_reg_item_t pcie_route;    /* PCIE 配置访问路由控制寄存器 */
    conf_reg_item_t pad_cfg;       /* PAD 驱动配置寄存器 */
    conf_reg_item_t compensation;  /* Compensation 状态寄存器 */
    conf_reg_item_t sata_phy;      /* SATA PHY 配置寄存器 */
    conf_reg_item_t sata_phy_in;   /* SATA PHY 内部控制寄存器 */
    conf_reg_item_t sata_phy_pll;  /* SATA PHY PLL 配置寄存器 */
    conf_reg_item_t usb_phy0;      /* USB2.0 PHY 配置寄存器 0 */
    conf_reg_item_t usb_phy1;      /* USB2.0 PHY 配置寄存器 1 */
    conf_reg_item_t usb_phy2;      /* USB2.0 PHY 配置寄存器 2 */
    conf_reg_item_t usb_phy3;      /* USB2.0 PHY 配置寄存器 3 */
    conf_reg_item_t usb_phy4;      /* USB2.0 PHY 配置寄存器 4 */
    conf_reg_item_t usb_phy5;      /* USB2.0 PHY 配置寄存器 5 */
    conf_reg_item_t usb_cfg;       /* USB2.0 配置寄存器 */
} conf_reg_t;

extern conf_reg_t ls2k1500_conf_reg;

/* 汇编入口：逐项 read → mask 比对 defaultv，全通过返回 0，任一项不符返回 1 */
uint64_t __conf_reg_diag(void);

/* 汇编入口：把当前实测值写回各项 defaultv，作为后续周期比对的基线（只读外设，不写外设） */
uint64_t __update_conf_reg(void);

#endif /* __CONF_REG_H__ */
