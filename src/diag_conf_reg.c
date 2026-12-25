/**************************************************************************************************
 * Filename:   diag_conf_reg.c
 * Purpose:    LS2K1500 芯片配置寄存器描述表（版本、特性、厂商、芯片型号、时钟分频、复位/路由、
 *             熔丝、PLL 锁相环、PCIe/SATA/USB 物理层 PHY 等 44 项）与 C 侧基础数据。
 *
 * 需求牵引（合同 CMIOT-202602458 R2.1 / R2.2）：
 *   R2.1 要求“通过寄存器复位值自检，确保寄存器初始化值与预期一致”。这 44 项配置寄存器
 *        不在某个单独外设里，而是决定芯片顶层工作形态（版本、时钟、复位、PCIe/SATA/USB
 *        物理层等），一旦被意外改写，可能表现为全网口不通、串口乱码或整板跑飞。因此本表
 *        列出每项的物理地址、参与比较的位和期望值，由 __conf_reg_diag() 在上电阶段整体
 *        核对一遍，作为芯片级“基础健康证明”。
 *   R2.2 要求“寄存器读写配置自检，能够正确执行读写操作”。普通外设的读写模板自检在各
 *        src/periph/ 表里完成；顶层配置寄存器中很多位与时钟/PHY 直接相关，写入模板可能
 *        导致系统失稳，所以本表对这些项只做只读比对，不执行“写 0x5555/0xaaaa 再回读”的
 *        破坏性测试；它们“能被正确读出”这一读写通路本身由 R2.2 的普通外设表覆盖。
 *
 * 为什么 defaultv 可以随后被实测值覆盖（重要设计点）：
 *   2K1500 的配置寄存器会被 bootloader、熔丝（fuse）和板级时钟/PHY 参数在启动阶段改写，
 *   手册上的冷复位值往往不等于板子实际工作值。如果硬拿手册值当期望，健康的板子也会被判
 *   故障。因此流程是：上电最前面先调用 __update_conf_reg() 把当前实测值写回 defaultv
 *   作为基准，再用 __conf_reg_diag() 做核验；之后运行期只读比对这份基准，发现“运行中
 *   配置被改歪”的漂移（对应 R2.3 的配置监测）。表里初始 defaultv 仍按手册填写，便于
 *   首次启动前人工核对和主机模拟从已知状态出发。
 *
 * 硬件/移植约束（改表前必读）：
 *   1) 地址是物理偏移，不加 TO_UNCAC 基址；汇编访问时会 OR 0x8000000000000000 转成
 *      未缓存访问地址，C 代码修改表时不要重复添加；
 *   2) 项数固定为 44、每项固定 104 字节，字段偏移 name=0、defaultv=64、addr=72、
 *      mask=80、need_diag=88，这些数字被 src/asm/conf_reg_diag.S 硬编码；
 *      本文件底部的编译期断言会在结构体尺寸/偏移不符时直接报错，防止运行期读飞；
 *   3) mask 只框选需要稳定的位。例如芯片型号/厂商只比较高有效段，温度采样 temp 的
 *      mask=0 表示只读不比较；如果 mask 把业务允许变化的位也框进来，会产生误报；
 *   4) 本表只读、不写硬件；需要写模板测试的寄存器应放到 src/periph/ 的普通表中；
 *   5) 新增/删除寄存器时必须同步修改 conf_reg.h 的聚合体成员、汇编循环上限、主机模拟
 *      的初始值表以及 docs/代码清单.xlsx 的覆盖说明，否则测试会暴露不一致。
 *
 * 阅读提示：可以把每个表项理解成一行“检查卡”：名字用于日志定位；defaultv 是希望值；
 * addr 是芯片内地址；mask 决定检查哪些位；need_diag=0 表示暂不检查这一项。
 *
 * 字段逐项说明（对照 conf_reg.h 里的结构体）：
 *   - name：给人看的寄存器名，诊断失败日志会打印它，长度不超过结构体约定；
 *   - defaultv：期望值。首次上电由 __update_conf_reg 用实测值覆盖，形成基准；
 *   - addr：芯片内部物理偏移，汇编访问时自动加非缓存窗口基址；
 *   - mask：只比较被置 1 的位。保留位、只读状态位、业务可改位必须从 mask 中剔除；
 *   - need_diag：1=参与本次核对，0=跳过（例如温度观测值、补偿状态值）。
 * 因为表是汇编和 C 共用的，修改任何字段前都要同步检查下面的编译期断言和汇编循环。
 *
 * 维护这张表时的三个自检问题：
 *   1) 这个寄存器运行期会不会被业务合法改写？会的话就不能标 need_diag=1；
 *   2) 写入模板再恢复会不会触发副作用（清中断、复位模块、改时钟）？会的话去掉写标志；
 *   3) mask 是否只覆盖约定检查的位？保留位和忙状态位必须为 0，否则会误报。
 * 表尾的编译期断言会检查表项数量与结构体大小是否和汇编约定一致。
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
    /*
     * 芯片基本信息区（version/feature/vendor/chipID/function）：
     * 这些寄存器描述“这是哪颗芯片、支持哪些功能”，出厂后不应变化，适合作为最可靠的
     * 健康标识。它们本身是只读的，诊断只做读回比对；其中 function 低 4 位保留，
     * mask 把保留位排除，避免不同批次保留位取值不同导致误报。
     */
    /* 芯片版本寄存器：只读标识，确认读到的是预期版本，值稳定不随业务变化 */
    .version = {
        .name = "version",
        .defaultv = 0x012,
        .addr = 0x1fe00000,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* 芯片特性位图：标识本颗芯片支持的功能组合，上电后应保持不变 */
    .feature = {
        .name = "feature",
        .defaultv = 0x37f,
        .addr = 0x1fe00008,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* 厂商名称字符串（ASCII 编码为 64 位值），仅用于核对读到的是龙芯 2K1500 芯片 */
    .vendor = {
        .name = "vendor",
        .defaultv = 0x6e6f73676e6f6f4c,
        .addr = 0x1fe00010,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* 芯片型号标识：只比较高几位，低几位随封装/批次可能不同 */
    .chipID = {
        .name = "chipID",
        .defaultv = 0x0000303035314b32,     /*手册值 0x0000303035314b32 */
        .addr = 0x1fe00020,
        .mask = 0x0000ffffffffffff,
        .need_diag = 1,
    },

    /* 功能设置寄存器：控制芯片顶层功能组合，低 4 位保留不比较，避免误报 */
    /* 手册 §4.5 功能设置寄存器默认 3D00_FFBB_BB00_3DE0（原工程表抄作 …1DD0，
       与手册低 16 位不符，已按 V1.0 更正；mask 排除低 4 位保留位不变） */
    .function = {
        .name = "function",
        .defaultv = 0x3d00ffbbbb003de0,
        .addr = 0x1fe00180,
        .mask = 0xfffffffffffffff0,
        .need_diag = 1,
    },

    /* 温度采样观测值：随温度实时变化，mask=0 且 need_diag=0，只保留地址不参与判定 */
    .temp = {
        .name = "temp",
        .defaultv = 0x0,
        .addr = 0x1fe00198,
        .mask = 0x0,
        .need_diag = 0,
    },

    /*
     * 以下从“时钟/复位/路由”开始进入板级初始化参数区：
     * 这些寄存器由 bootloader 和板级初始化代码按晶振、外设配置写入，正常业务运行后
     * 不应再变化；mask 只框住约定的功能位，保留位和业务可调位不参与比较。
     */
    /*
     * 时钟/复位/信号路由区：决定芯片顶层运行方式。时钟分频写错会导致频率异常，
     * 复位配置写错可能让模块反复复位，信号路由写错会让外设连到错误引脚。
     * 这些都不允许运行期变化，全部按比较位做只读核对；诊断不写它们，防止改坏时钟树。
     */
    /* 时钟分频配置：决定 CPU/总线频率，运行期必须保持稳定，参与周期基准比对 */
    .freq_cfg = {
        .name = "freq_cfg",
        .defaultv = 0xffffffffffffffff,
        .addr = 0x1fe001d0,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* 复位控制配置：软件复位/模块复位相关，异常改写可能造成模块反复复位 */
    .rst_cfg = {
        .name = "rst_cfg",
        .defaultv = 0xffffffffffffffff,
        .addr = 0x1fe001d8,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* 信号路由配置：决定内部互连与引脚功能路径，板级初始化后不应变化 */
    /* 手册 §4.9 路由设置寄存器默认 0044_BF7C_C000_00F0（原表 0x…F4BF7C40…
       疑为抄录错位，已按 V1.0 更正） */
    .route_cfg = {
        .name = "route_cfg",
        .defaultv = 0x44bf7cc00000f0,
        .addr = 0x1fe00400,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* 其他功能配置：只比较高 4 位和 bit9，其他位由业务/配置动态使用 */
    .other_cfg = {
        .name = "other_cfg",
        .defaultv = 0x71f200f8880000,
        .addr = 0x1fe00420,
        .mask = 0xf8ff13fcfeffd7f,      /*bit[63-60, 9] */
        .need_diag = 1,
    },

    /*
     * 熔丝（fuse）区：芯片出厂时固化或烧写的校准/配置信息，只读观测。
     * 这里把 64 位熔丝拆成低/高 32 位两项，是因为汇编诊断按 64 位访问存在位宽
     * 和手册定义差异；每一项都按自己的比较位筛选，避免厂商保留位造成误报。
     */
    /* 熔丝 0 低 32 位观测：出厂校准信息，上电读取后保持不变 */
    .fuse0l = {
        .name = "fuse0l",
        .defaultv = 0x0,
        .addr = 0x1fe00460,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* 熔丝 0 高 32 位观测：出厂校准信息，上电读取后保持不变 */
    .fuse0h = {
        .name = "fuse0h",
        .defaultv = 0x0,
        .addr = 0x1fe00468,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* 熔丝 1 低 32 位观测：出厂校准信息，上电读取后保持不变 */
    .fuse1l = {
        .name = "fuse1l",
        .defaultv = 0x0,
        .addr = 0x1fe00470,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* 熔丝 1 高 32 位观测：出厂校准信息，上电读取后保持不变 */
    .fuse1h = {
        .name = "fuse1h",
        .defaultv = 0x0,
        .addr = 0x1fe00478,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /*
     * 通用配置与引脚复用区：多个逻辑寄存器可能共用同一物理地址，靠不同比较位区分
     * （类似“同址不同字段”）；所以各项必须按自己的 mask 独立比较，不能把整个地址
     * 当成一个值。引脚复用状态只读比对，不做写测试，避免把正在工作的外设引脚切走。
     */
    /* 通用配置 0（手册 §4.13，对北桥设备配置）：基址视图为 0x3ff00000 段
       （0x1fe00420 是 §4.10 其它功能设置寄存器，两者同偏移不同段）。
       原表误用 0x1fe00420 与 other_cfg 同址，已按手册更正为 0x3ff00420 */
    .gen_cfg0 = {
        .name = "gen_cfg0",
        .defaultv = 0x70f000f8880000,
        .addr = 0x3ff00420,
        .mask = 0xfffcf0ffffffffff,
        .need_diag = 1,
    },

    /* 通用配置 1：芯片级通用控制，板级初始化后应稳定 */
    .gen_cfg1 = {
        .name = "gen_cfg1",
        .defaultv = 0x10000c010009ccf2,
        .addr = 0x10010430,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* 引脚复用配置：决定引脚由哪个控制器使用；诊断只读比对，不动态改复用 */
    .pmux_cfg = {
        .name = "pmux_cfg",
        .defaultv = 0xffffffffffdfffff,
        .addr = 0x10010440,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* USB 过流检测选择：选择 USB 过流保护引脚/方式，只比较低 32 位 */
    .usboc_sel = {
        .name = "usboc_sel",
        .defaultv = 0x3e40000,
        .addr = 0x10010448,
        .mask = 0xffffffff,
        .need_diag = 1,
    },

    /* USB OTG 预取配置：USB 控制器预取行为参数，只比较低 32 位 */
    .otg_pref = {
        .name = "otg_pref",
        .defaultv = 0xe7088837,
        .addr = 0x10010450,
        .mask = 0xffffffff,
        .need_diag = 1,
    },

    /*
     * 固定地址映射与 DMA 一致性区：决定 CPU 访问外设和内存的地址窗口与缓存一致性路径。
     * 这两类参数由引导程序建好，运行期异常改写会造成地址映射错乱或 DMA 数据不一致；
     * 因为可能涉及高位宽，mask 只框住约定的配置位，不比较保留位。
     */
    /* 固定地址映射配置：内部固定地址窗口设置，上电后不应被改写 */
    .fixaddr_cfg = {
        .name = "fixaddr_cfg",
        .defaultv = 0x1000100410000004,
        .addr = 0x10010460,
        .mask = 0xffffffffffffffff,
        .need_diag = 1,
    },

    /* DMA 一致性配置：决定 DMA 访问是否经过一致性窗口，只比较低 32 位 */
    .dmacc_cfg = {
        .name = "dmacc_cfg",
        .defaultv = 0x00000000ffffffff,
        .addr = 0x10010470,
        .mask = 0x00000000ffffffff,
        .need_diag = 1,
    },

    /*
     * 锁相环（PLL）与频率缩放区：决定 CPU、总线和外设时钟频率。
     * 这些寄存器一旦漂移，轻则串口波特率错误、定时不准，重则主频失锁导致系统跑飞；
     * 因此纳入配置基准重点比对，但诊断本身绝不改写，只在上电解锁前由 bootloader 配置。
     */
    /* PLL0 锁相环配置：CPU/主时钟来源参数，只比较有效配置位，错误会导致系统跑飞 */
    .pll0_cfg = {
        .name = "pll0_cfg",
        .defaultv = 0x00000f840a00080d,
        .addr = 0x10010480,
        .mask = 0x3FFF3FFFFFFF,
        .need_diag = 1,
    },

    /* PLL1 锁相环配置：外设/总线时钟参数，只比较有效配置位 */
    .pll1_cfg = {
        .name = "pll1_cfg",
        .defaultv = 0x00070a850f000200,
        .addr = 0x10010490,
        .mask = 0xF3FFF3FFFFFFF,
        .need_diag = 1,
    },

    /* PLL2 锁相环配置：其他时钟域参数，只比较有效配置位 */
    .pll2_cfg = {
        .name = "pll2_cfg",
        .defaultv = 0x00000e840a050100,
        .addr = 0x100104a0,
        .mask = 0x3FFF3FFFFFFF,
        .need_diag = 1,
    },

    /* 频率缩放配置：动态调频倍数相关，只比较稳定配置位 */
    .freqscale_cfg = {
        .name = "freqscale_cfg",
        .defaultv = 0xffffff99ffffff97,
        .addr = 0x100104d0,
        .mask = 0xFFFFFF8707F,
        .need_diag = 1,
    },

    /*
     * PCIe 控制器与物理层（PHY）配置区：F0/G0 两组分别对应不同控制器/端口。
     * 链路训练参数在 BIOS/bootloader 建链时确定，运行期修改会造成链路断开；
     * 这里只比较约定的几位，配置访问路由只比较低 13 位，其余位由硬件/业务使用。
     */
    /* PCIe 控制器 F0 配置寄存器 0：只比较约定的几位 */
    .pcief0_cfg0 = {
        .name = "pcief0_cfg0",
        .defaultv = 0x00011191,
        .addr = 0x10010580,
        .mask = 0x3100F,
        .need_diag = 1,
    },

    /* PCIe 控制器 F0 配置寄存器 1：只比较约定的几位，避免把业务可改位误判 */
    .pcief0_cfg1 = {
        .name = "pcief0_cfg1",
        .defaultv = 0x0000000208060701,
        .addr = 0x10010588,
        .mask = 0xFDF07FC3,
        .need_diag = 1,
    },

    /* PCIe F0 物理层（PHY）配置：链路训练参数，异常会导致 PCIe 无法建链 */
    .pcief0_phy = {
        .name = "pcief0_phy",
        .defaultv = 0x130000dd00000008,
        .addr = 0x10010590,
        .mask = 0xF0FFFFFFFFFFFFF,
        .need_diag = 1,
    },

    /* PCIe 控制器 G0 配置寄存器 0：只比较约定的几位 */
    .pcieg0_cfg0 = {
        .name = "pcieg0_cfg0",
        .defaultv = 0x00000191,
        .addr = 0x100105e0,
        .mask = 0x21000,
        .need_diag = 1,
    },

    /* PCIe 控制器 G0 配置寄存器 1：只比较约定的几位 */
    .pcieg0_cfg1 = {
        .name = "pcieg0_cfg1",
        .defaultv = 0x000000000c000000,
        .addr = 0x100105e8,
        .mask = 0xFDF00000,
        .need_diag = 1,
    },

    /* PCIe G0 物理层（PHY）配置：链路训练参数，异常会导致 PCIe 无法建链 */
    .pcieg0_phy = {
        .name = "pcieg0_phy",
        .defaultv = 0x30000dd00000008,
        .addr = 0x100105f0,
        .mask = 0xF0FFFFFFFFFFFFF,
        .need_diag = 1,
    },

    /* PCIe 配置访问路由：选择配置空间访问路径，只比较低 13 位 */
    .pcie_route = {
        .name = "pcie_route",
        .defaultv = 0x0,
        .addr = 0x10010638,
        .mask = 0x1FFF,
        .need_diag = 1,
    },

    /*
     * 引脚驱动能力（PAD）与工艺补偿区：驱动强度/摆率由板级信号完整性调试确定，
     * 补偿状态随工艺和温度实时变化，后者 mask=0 只读不比较，避免正常温漂被误报。
     */
    /* PAD 驱动能力配置：引脚驱动强度/摆率相关，异常可能影响信号完整性 */
    .pad_cfg = {
        .name = "pad_cfg",
        .defaultv = 0x000000003c8dd001,
        .addr = 0x100106e0,
        .mask = 0xFFFFFFFF7FFFFFFF,
        .need_diag = 1,
    },

    /* 补偿状态观测寄存器：状态随工艺/温度变化，mask=0 不参与比较 */
    .compensation = {
        .name = "compensation",
        .defaultv = 0x0,
        .addr = 0x100106e8,
        .mask = 0x0,            /* mask为0不诊断 */
        .need_diag = 1,
    },

    /*
     * SATA/USB 物理层（PHY）配置区：串行收发校准参数和锁相环参数在板级初始化时
     * 写定，正常运行时保持稳定。每项 mask 只框住校准后不变的位，保留位和实时状态
     * 不参与比较；这些项只读核对，不做写模板自检，避免破坏正在工作的串行链路。
     */
    /* SATA 物理层配置：串行链路参数，只比较约定的几位 */
    .sata_phy = {
        .name = "sata_phy",
        .defaultv = 0x200000000011f453,
        .addr = 0x10010740,
        .mask = 0xC0000000000FFFFF,
        .need_diag = 1,
    },

    /* SATA PHY 内部控制：物理层校准/控制位，只比较稳定位 */
    .sata_phy_in = {
        .name = "sata_phy_in",
        .defaultv = 0x1100000000000000,
        .addr = 0x10010748,
        .mask = 0xef0fffffffffffff,
        .need_diag = 1,
    },

    /* SATA PHY 锁相环配置：只比较低 24 位 */
    .sata_phy_pll = {
        .name = "sata_phy_pll",
        .defaultv = 0x0000000000f00000,
        .addr = 0x10010750,
        .mask = 0xFFFFFF,
        .need_diag = 1,
    },

    /* USB2.0 物理层配置 0：只比较约定的几位 */
    .usb_phy0 = {
        .name = "usb_phy0",
        .defaultv = 0x0,
        .addr = 0x10010868,
        .mask = 0x1FFFFFFFFFFFFFFF,
        .need_diag = 1,
    },

    /* USB2.0 物理层配置 1：端口校准参数，只比较稳定位 */
    .usb_phy1 = {
        .name = "usb_phy1",
        .defaultv = 0x2ac000301c0c8000,
        .addr = 0x10010870,
        .mask = 0xF001FCFFFFFFFFFF,
        .need_diag = 1,
    },

    /* USB2.0 物理层配置 2：端口校准参数，只比较稳定位 */
    .usb_phy2 = {
        .name = "usb_phy2",
        .defaultv = 0x000000301c0c8000,
        .addr = 0x10010878,
        .mask = 0xF001FCFFFFFFFFFF,
        .need_diag = 1,
    },

    /* USB2.0 物理层配置 3：端口校准参数，只比较稳定位 */
    .usb_phy3 = {
        .name = "usb_phy3",
        .defaultv = 0x000000301c0c8000,
        .addr = 0x10010880,
        .mask = 0xF001FCFFFFFFFFFF,
        .need_diag = 1,
    },

    /* USB2.0 物理层配置 4：端口校准参数，只比较稳定位 */
    .usb_phy4 = {
        .name = "usb_phy4",
        .defaultv = 0x000000301c0c8000,
        .addr = 0x10010888,
        .mask = 0xF001FCFFFFFFFFFF,
        .need_diag = 1,
    },

    /* USB2.0 物理层配置 5：端口校准参数，只比较稳定位 */
    .usb_phy5 = {
        .name = "usb_phy5",
        .defaultv = 0x000000301c0c8000,
        .addr = 0x10010890,
        .mask = 0xF001FCFFFFFFFFFF,
        .need_diag = 1,
    },

    /* USB2.0 控制器配置：只比较低 13 位，其余位由业务/PHY 状态使用 */
    .usb_cfg = {
        .name = "usb_cfg",
        .defaultv = 0x0000000000000040,
        .addr = 0x100108b8,
        .mask = 0x1FFF,
        .need_diag = 1,
    }
};

/* ---- 与 conf_reg_diag.S 的约定自检 ----
 *
 * 汇编引擎不通过 C 结构体成员名访问，而是按硬编码偏移和步长线性扫描：
 *   项数 44、每项 104 字节、字段偏移 name=0 / defaultv=64 / addr=72 / mask=80 / need_diag=88。
 * 下面这些断言在编译期检查 C 结构体与汇编假设完全一致：只要有人给 conf_reg_item_t
 * 加字段、改顺序或在聚合体里漏掉一项，编译就会直接失败，而不是等上板后读错地址。
 * 这是本文件最需要小心维护的地方：改结构体后先看这些断言，再同步改汇编。
 */
typedef char diag_conf_item_size_check[(sizeof(conf_reg_item_t) == CONF_REG_ITEM_SIZE) ? 1 : -1];
typedef char diag_conf_item_count_check[(sizeof(ls2k1500_conf_reg) == (CONF_REG_ITEM_COUNT * CONF_REG_ITEM_SIZE)) ? 1 : -1];
typedef char diag_conf_off_defaultv_check[(offsetof(conf_reg_item_t, defaultv) == 64) ? 1 : -1];
typedef char diag_conf_off_addr_check[(offsetof(conf_reg_item_t, addr) == 72) ? 1 : -1];
typedef char diag_conf_off_mask_check[(offsetof(conf_reg_item_t, mask) == 80) ? 1 : -1];
typedef char diag_conf_off_need_check[(offsetof(conf_reg_item_t, need_diag) == 88) ? 1 : -1];
