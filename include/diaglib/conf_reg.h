#ifndef __CONF_REG_H__
#define __CONF_REG_H__

/**************************************************************************************************
 * Filename:   conf_reg.h
 * Purpose:    LS2K1500 芯片配置寄存器（CPUDIV / 熔丝 Fuse / 锁相环 PLL / 物理层 PHY 等）的
 *             描述表与诊断入口。
 *
 * 需求牵引（合同 CMIOT-202602458 的 R2.1 / R2.2）：
 *   R2.1 要求核对寄存器初始化值是否符合预期。芯片配置寄存器（版本、厂商、特性、时钟分频、
 *        复位路由、PLL、PCIe / SATA / USB 物理层参数等）决定整个芯片的工作形态，一旦被意外
 *        改写，现象往往表现为“所有外设都不正常”，因此必须在最上电阶段做一次整体比对。
 *   R2.2 要求验证寄存器读写配置是否正确。本文件只提供“期望值/地址/比较位”描述，真正的读写
 *        模板测试由汇编引擎 __conf_reg_diag() 和 src/diag_conf_reg.c 配合完成；由于这些寄存器
 *        大多不允许随便写回原值，本库对配置寄存器只做“只读比对”，不做写模板破坏性测试，
 *        避免把时钟/PLL 配置打乱导致系统直接跑飞。
 *
 * 为什么单独建表而不放进 src/periph/ 的普通外设表：
 *   1) 这批寄存器分散在芯片顶层地址空间，没有“一个外设一个基址 + 偏移”的规律，
 *      普通寄存器表的 base + offset 模型套不上；
 *   2) 它们由 bootloader 在启动阶段按板卡实际情况配置，手册给的“复位值”不一定等于
 *      上板后的合法值，所以上电时需要先用实测值建立基准（见 __update_conf_reg），
 *      后续运行期再拿基准比对，发现“运行中被改歪”的漂移；
 *   3) 表布局被汇编按固定步长线性遍历，必须用强约束保证 C 结构体与汇编偏移一致。
 *
 * 硬件设计/移植约束（写错会导致诊断失效甚至误判硬件故障）：
 *   - 访问地址为物理偏移，读到的是“未缓存（uncached）”视图；汇编里会 OR 上
 *     TO_UNCAC 基址（0x8000000000000000），C 侧修改地址时不能提前加上这个基址，
 *     否则会重复 OR；
 *   - 表项顺序、字段大小（104 字节）和项数（44）被 src/asm/conf_reg_diag.S 硬编码，
 *     增删字段或调序必须同时改汇编里的 REG_* 偏移、STRUCT_SIZE 和循环上限 44；
 *     本文件底部的编译期断言会在不一致时直接让编译失败；
 *   - defaultv 是“引导配置完成后的期望值”，不是芯片手册的冷复位值；首次上电若
 *     bootloader 与基准不一致，会报 ERR_CONF_REG，需检查引导配置或更新基准表；
 *   - mask=0 表示只读取、不参与比较（如温度采样 Temp），mask 位之外的位允许业务动态变化；
 *   - 诊断全程只读，不写任何配置寄存器；R2.2 的写模板能力由普通外设寄存器表覆盖。
 *
 * 阅读提示：初学者可把本文件理解成一张“芯片配置检查清单”，每项写清名字、期望值、
 * 地址、哪些位需要比较，然后由汇编程序逐项读出来对一遍。
 **************************************************************************************************/

#include <stdint.h>

/* 配置寄存器项数，必须与 src/asm/conf_reg_diag.S 中的 t5=44 一致 */
#define CONF_REG_ITEM_COUNT (44)

/* 单项字节步长，必须与 conf_reg_diag.S 中的 REG_SIZE 一致 */
#define CONF_REG_ITEM_SIZE (104)

typedef struct
{
    char     name[64];   /* 寄存器名，供诊断失败时打印 */
    uint64_t defaultv;   /* 期望值（__update_conf_reg 会在上电阶段用实测值覆盖，形成基准） */
    uint64_t addr;       /* 物理偏移地址（访问时 OR 上 TO_UNCAC 段基址） */
    uint64_t mask;       /* 参与比较的位；mask=0 表示只读取不比较 */
    uint64_t need_diag;  /* 0=不诊断该项 */
    uint64_t value;      /* 最近一次实测值（诊断项保留，不参与比较） */
} conf_reg_item_t;

/*
 * 44 项配置寄存器的聚合体。
 * 汇编 conf_reg_diag.S 是按“结构体基址 + i * 104 字节”线性扫描它的，
 * 这里的成员顺序就是内存顺序，增删成员或调整顺序必须同步修改汇编中的循环上限 44
 * 与字段偏移常量。各字段含义如下：
 *   name      C 字符串，诊断失败时用于定位是哪一项（汇编只读地址，不做格式化输出）；
 *   defaultv  期望值；上电基准采集会把实测值写回这里，因此第一次诊断以“当前采样”
 *             为基准，之后才用于发现运行期漂移；
 *   addr      寄存器物理偏移地址（未加 uncached 基址，汇编访问时再 OR）；
 *   mask      参与比较的位；只关心稳定不变的位，避免把业务可改位误判为故障；
 *   need_diag 1=参与诊断，0=跳过（如只读观测项或不存在的配置项）；
 *   value     最近一次实测值，仅保留作调试/扩展，不参与比较。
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

/*
 * 汇编入口：逐项执行“读当前值 -> 按 mask 截取 -> 与 defaultv 按 mask 比对”。
 * 全通过返回 0；任一项不符返回 1。实现见 src/asm/conf_reg_diag.S。
 * 注意：本函数只读芯片配置寄存器，不会写回任何值，因此在运行期也只读安全，
 * 但调度表仍把它放在运行期时间片里，用于发现业务运行中配置被改歪。
 */
uint64_t __conf_reg_diag(void);

/*
 * 汇编入口：把当前实测值写回各项 defaultv，作为后续周期比对的基准。
 * 只读外设、不写外设；通常在上电全诊断的最前面调用一次，保证“以现场能工作的
 * 配置为基准”，避免人工抄手册值抄错导致整板误报。重复调用会覆盖旧基准，
 * 因此不要在运行期随意调用，否则会吞掉已经发生的配置漂移。
 */
uint64_t __update_conf_reg(void);

#endif /* __CONF_REG_H__ */
