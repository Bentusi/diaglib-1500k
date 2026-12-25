/**************************************************************************************************
 * Filename:   diag_sched.c
 * Purpose:    diaglib-1500k 的状态机与时间片调度器 —— 本库相对原 src/diag 的核心增量。
 *
 *             要解决的问题：
 *             1) 原工程把"上电全诊断"和"周期诊断"塞在同一组入口里，靠调用顺序隐式决定行为：
 *                diagIntfSaveDevRegInit() 把文件内全局 start_cycle_read 置 1，之后的
 *                diagIntfDevReg() 才退化成只读比对。一旦漏调快照，周期诊断就会往正在被
 *                业务使用的外设寄存器里写 0x5555/0xaaaa 模板。这里把阶段变成显式状态。
 *             2) 原 diagHardwareCycle() 只有两档，且步长悬殊：第 0 步一次性跑完
 *                通用寄存器 + 10 类指令 + 44 项配置寄存器 + 40 个外设寄存器组，
 *                第 1 步跑 512B RAM。前者是单个时间片的数十倍，而主控周期 15ms 内
 *                任务已用掉约 9ms（见 docs/调试记录.md 的周期耗时实测），必须按项切细，
 *                并核算每片耗时。
 *             3) 运行阶段不得对外设做初始化/复位/模式切换。本文件与 diag_io.h 的写保护
 *                共同保证：RUN 阶段库对外设的写次数恒为 0，且可被计数校验（sample 里断言）。
 *
 *             调度模型：
 *               - 建表：diag_init() 按静态描述表展开成时间片序列，外设片按通道展开；
 *                 只有寄存器表里确实存在 CYCLE_READ 项的外设通道才进运行序列，
 *                 避免旧实现 40 项全排、多数在周期模式下什么都不检查的空转。
 *               - 推进：每次 diag_run_step() 在 window_us 时间窗内连续执行整数个时间片，
 *                 装不下下一个片就退出；一轮走完即返回，不在单个周期内刷完整轮。
 *               - 每片单独进出临界区，中断延迟上限 = 单片耗时，而不是整窗口耗时。
 *
 * 需求牵引（为什么调度器要这样设计）：
 *   - 交付-1/交付-2 要求诊断库既能“上电全范围检查”，又能在主控运行期间周期性体检；
 *     R2.1/R2.2/R2.3 的寄存器诊断、R3.1 指令集诊断、R5.1 RAM/ROM 诊断以及
 *     R1.2/R4.1/R4.2/R5.2/R6.2/R7.2/R7.3/R8.2/R8.3/R9.2/R10.2/R11.2/R12.2 的功能级
 *     诊断都要被统一的入口调度，不能各功能各写一套定时器或全局变量。
 *   - 业务主控周期很短（实测约 15ms，任务本身占掉约 9ms），任何一项诊断都不能长时间
 *     独占处理器，更不能在业务使用外设时改写外设寄存器。因此本文件把全部检查拆成
 *     “时间片”，每次 diag_run_step() 只在配置的时间窗 window_us 内执行若干片。
 *   - 上电阶段（DIAG_PHASE_BOOT）允许做“写模板-回读-恢复”的写型自检，因为此时业务
 *     驱动尚未接管外设；运行阶段（DIAG_PHASE_RUN）只允许只读比对和读写诊断库独占的
 *     RAM 工作区，且由 diag_io.h 的写保护再次兜底，保证运行期外设写次数为 0。
 *
 * 调度模型与关键限制：
 *   - diag_init() 只建“时间片表”，不碰硬件；表来源是下面的 g_item_desc[] 和功能项
 *     注册表，外设时间片按板级 chan_mask 裁剪，缺失通道直接不建片（缺项 = 禁用）。
 *   - 每片都有预计耗时 est_us，调度器用它在窗口内判断“下一片还放不放得下”；运行期
 *     还会把实测最大耗时写回 est_us，使后续切分逐渐贴合真实硬件速度。
 *   - 每片单独进入临界区（关中断），所以中断延迟上限是单片耗时而不是整个 window_us；
 *     时间片内部不得睡眠或忙等太久，功能级等待必须在硬件前提中声明并受时间窗约束。
 *   - 时间片总数上限 MAX_SLICES=96，改名缓冲区 NAME_BYTES=40；超出会在建表时报
 *     ERR_DIAG_PARAM，而不是越界写内存。新增外设/通道时要同步检查这两项容量。
 *   - 调度器不直接认任何寄存器地址，也不认识具体外设；它只调用统一的执行函数。
 *     这样换板卡时只改 port/board 配置，换芯片时只增删 src/periph/ 文件。
 *   - 时间窗约束是“尽力而为 + 如实记账”：如果第一个片本身就超过 window_us，为保证
 *     每轮都有推进仍会执行它，并把 overrun 计数加 1，由业务侧据此调整 window_us 或
 *     把大项再拆小；调度器不会偷偷跳过检查。
 *
 * 本库的文件组织（一个物理外设一个文件，总体配置集中一处）：
 *               include/diaglib/diag_config.h + src/diag_config.c —— 移植层/运行层/板级层三段配置与能力协商；
 *               src/periph/diag_<外设>.c                          —— 该外设的寄存器表、基址换算、诊断入口、组描述符；
 *               src/diag_groups.h                                 —— 组描述符宏与各 extern 声明；
 *               src/diag_reg_groups.c                             —— 组注册表（枚举顺序即建片与基准采集顺序）；
 *               src/diag_reg_diag.c                               —— 寄存器级诊断引擎与错误码归一；
 *               src/feat/diag_feat_*.c                            —— 功能级诊断（回环/读写/定时比对），按名字取寄存器；
 *               src/feat/diag_feat_common.c                       —— 功能项注册表，本文件按它追加功能时间片；
 *               src/diag_sched.c（本文件）                        —— 唯一的状态所有权与时间片调度，不认识任何寄存器地址。
 * 合同需求:   交付-1/交付-2 的统一分片调度：R2.1~R2.3 寄存器级、R3.1 指令集、R5.1 RAM/ROM、R6.2/R7.3/R8.3/R9.2/R10.2/R11.2/R12.2 功能级
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <string.h>

#include "diag_api.h"
#include "diag_internal.h"
#include "errno_diag.h"
#include "peripheral_reg.h"
#include "ram_diag.h"
#include "diag_kernel.h"
#include "feat/diag_feat.h"

#define DIAG_VERSION_STR "diaglib-1500k 1.0.0 (LS2K1500)"

/*
 * 时间片容量：96 个足够覆盖当前全部外设通道 + 指令分片 + 功能项；超出时建表失败，
 * 避免静态数组越界。若以后新增大量通道，优先调整这里并复核 RAM 占用。
 */
#define MAX_SLICES (96)
/* 时间片名字最大长度（含结尾 0），用于日志和状态查询；超出部分截断。 */
#define NAME_BYTES (40)
/*
 * 预计耗时估算参数（单位微秒）：
 *   US_PER_REG：按“每个寄存器最多写一次再回读一次、每次约 2us”估算，属于经验值，
 *               上板后会被实测值修正，这里只影响首轮时间窗切分是否保守；
 *   US_PER_DEV：每个外设片的固定开销（基地址换算、PCIe 配置空间访问等）。
 */
#define US_PER_REG (4u) /* 单个寄存器的预计诊断耗时：按"每寄存器最多 2 次访问(写+回读)、每次约 2us"折算，需上板标定 */
#define US_PER_DEV (8u)  /* 每个外设片的固定开销（基址换算、PCIe 配置读等） */

/*
 * 时间片执行函数原型：arg 对非外设项是片序号/展开索引，对外设项是通道号；
 * phase 告诉执行函数当前是上电阶段还是运行阶段（决定能不能写寄存器）。
 */
typedef int (*diag_exec_fn)(uint64_t arg, diag_phase_t phase);

/*
 * 静态描述项：建表模板，不是最终时间片。外设项会按组描述符里的通道数和板级
 * chan_mask 展开成多个时间片；非外设项用 channels 直接指定展开个数。
 */
typedef struct
{
    const char  *name;     /* 片名（外设项自动追加通道号） */
    const char  *group;    /* 寄存器组名（非外设项为 NULL） */
    uint32_t     grp_bit;  /* DIAG_GRP_* */
    uint64_t     channels; /* 非外设项的展开片数；外设项填 0，通道数取自寄存器组描述符 */
    diag_exec_fn fn;
    uint32_t     est_us;   /* 非外设项的预计耗时；外设项忽略此值，按寄存器数折算 */
    uint8_t      kind;     /* diag_slice_kind_t */
    uint8_t      boot_only;/* 1=只参与上电全诊断 */
} item_desc_t;

/*
 * 一个可独立调度的时间片：保存名称、分组、上/运行两阶段是否参与、执行函数与参数，
 * 以及运行期的统计信息（执行次数、错误次数、最近错误码、实测最大耗时）。
 * est_us 初值是静态估算，运行期会被实测耗时向上修正，用于下一轮窗口预算。
 */
typedef struct
{
    char         name[ NAME_BYTES ];
    uint32_t     grp_bit;
    uint8_t      kind;
    uint8_t      in_boot;
    uint8_t      in_run;
    uint32_t     est_us;
    diag_exec_fn fn;
    uint64_t     arg;

    uint32_t     runs;
    uint32_t     errors;
    int          last_err;
    uint64_t     max_us;
} slice_t;

/*
 * 调度器全局状态。整个进程/整块板只有一个实例，所有接口通过它共享状态；
 * 这样做是为了让状态归属唯一，避免原工程那样多个文件靠全局变量隐式传递阶段。
 *   - port/cfg：diag_init() 保存的移植层与运行层配置副本（cfg 是值拷贝，板配置在
 *     diag_config.c 中已绑定为指针）；
 *   - phase：当前阶段，任何时刻对外见到的阶段只有 BOOT 或 RUN；
 *   - ready：是否已成功装载并建表，未装载时所有执行接口直接返回 ERR_DIAG_NOT_INIT；
 *   - slices/run_order/run_total/run_pos：时间片表及运行顺序当前位置；
 *   - view：对外只读视图，供 diag_item_table() 返回，不暴露内部统计写权限；
 *   - wr_blocked/wr_issued：写保护计数，用于验证运行期绝对没有外设写操作。
 */
typedef struct
{
    const diag_port_t *port;
    diag_config_t      cfg;
    diag_phase_t       phase;
    int                ready;

    slice_t            slices[ MAX_SLICES ]; /* 全部时间片，上电按顺序遍历 */
    uint32_t           slice_cnt;            /* 实际建出的时间片数量 */

    uint16_t           run_order[ MAX_SLICES ]; /* 参与运行序列的片下标，紧凑排列 */
    uint16_t           run_total;
    uint16_t           run_pos;                 /* 下一个待执行的 run_order 下标 */
    uint8_t            round_done;

    diag_item_info_t   view[ MAX_SLICES ];      /* diag_item_table() 的返回视图 */

    diag_run_stat_t    st;

    ramDiag_t          ram; /* RAM 诊断进度状态（地址、分片大小、剩余量、算法、模式） */
    romDiag_t          rom; /* 常量区 CRC 进度状态（同上，另含基准 CRC） */

    uint64_t           wr_blocked; /* 运行期被写保护拦截的写次数（应为 0） */
    uint64_t           wr_issued;  /* 诊断库实际发起并通过检查的写次数（仅上电阶段增长） */
} diag_state_t;

static diag_state_t g_diag;

/* ---- 特殊时间片 ----
 * 通用寄存器/指令/配置寄存器等项直接调用 diag_kernel.c 的入口；
 * RAM/ROM 需要跨次保存分片进度，所以用下面三个薄包装把状态指针传给执行函数，
 * 执行函数本身不感知调度器的存在。 */

/* 基准采集片：调用寄存器引擎扫描所有外设组，只读记录可供比对的初始值。 */
static int slice_baseline_reg(uint64_t arg, diag_phase_t phase);
/* RAM 诊断片：把全局 RAM 进度状态交给 diagIntfRam，由它推进一个分片。 */
static int slice_ram(uint64_t arg, diag_phase_t phase);
/* 常量区 CRC 诊断片：推进一个分片并在轮末比较基准 CRC。 */
static int slice_rom(uint64_t arg, diag_phase_t phase);

/* ---- 外设通道展开数（取自 src/periph/ 里的寄存器组描述符，本文件不再重复定义）---- */

/*
 * 静态描述表 —— 顺序即上电阶段的执行顺序，也是运行阶段一轮内的推进顺序。
 * 排布原则：
 *   1) 先采基准（纯读），再做任何可能改寄存器的动作。这样即便上电阶段的恢复写入
 *      出了偏差，运行阶段也会以基准漂移的形式报出来，而不是把错误基准静默带上；
 *   2) CPU 侧（通用寄存器/指令）在前，外设次之，最重的 RAM/ROM 放最后；
 *   3) RAM/ROM 自管内部当前位置，各只占一个表项。
 * channels：外设项填 0，建片时按 group 从寄存器组描述符取实际通道数；
 *           非外设项（指令类等）填展开个数。
 *
 * 字段说明（避免看表时反复翻结构体）：
 *   名称、组名：组名非 NULL 表示按 src/periph/ 中注册的外设组展开，NULL 表示单项；
 *   grp_bit：需求分组位，用于 group_mask 裁剪以及界面按类统计；
 *   channels：仅非外设项有效，表示一次展开成多少个时间片（如指令分片数）；
 *   fn/est_us：执行函数与预估耗时（外设项忽略 est_us，由寄存器条数折算）；
 *   kind：给外部展示的片类型（只读、设备写、RAM 读写、CRC 等）；
 *   boot_only：1 表示只在上电阶段参与（例如基准采集不能在运行期反复做）。
 *
 * 表中各项的顺序不是随便排的：
 *   - reg_baseline 必须先于所有外设项，先记录“业务接管前”的寄存器初值；
 *     diag_boot_diag 收尾时还会再重采一次，运行期比对以收尾基准为准；
 *   - gen_reg/inst 只碰 CPU 通用寄存器和运算单元，放在外设之前，出错也不影响外设状态；
 *   - conf_reg_baseline 与 conf_reg 相邻：先只读采集配置寄存器参照值，再在后续检查中
 *     与之比较，避免把写型测试造成的临时值当成基准；
 *   - 外设片全部用 DIAG_SL_DEV_WR：表示上电阶段可能写寄存器，但运行阶段只做只读项，
 *     实际是否写由执行函数和 diag_io 写保护共同决定；
 *   - ram/rom 放最后，因为 RAM 要关中断逐片读写、ROM 要计算大量 CRC，最耗时。
 */
static const item_desc_t g_item_desc[] = {
    /* --- 纯只读基准：只读取通用寄存器与配置寄存器初值，绝不改写外设 --- */
    { "reg_baseline"     , NULL              , DIAG_GRP_INT_REG , 1, slice_baseline_reg, 0, DIAG_SL_READONLY, 1 },

    /* --- 处理器核心：通用寄存器与指令集分片（R2.1/R3.1），不访问外设 --- */
    { "gen_reg"          , NULL              , DIAG_GRP_KERNEL  , 1, diag_item_gen_reg, 60, DIAG_SL_READONLY, 0 },
    { "inst"             , NULL              , DIAG_GRP_INST    , DIAG_INST_SLICES, diag_item_inst, 150, DIAG_SL_READONLY, 0 },

    /* --- 配置寄存器：先采基准，再逐项读写比对（R2.1/R2.2） --- */
    { "conf_reg_baseline", NULL              , DIAG_GRP_CONF_REG, 1, diag_item_conf_reg_baseline, 20, DIAG_SL_READONLY, 1 },
    { "conf_reg"         , NULL              , DIAG_GRP_CONF_REG, 1, diag_item_conf_reg, 30, DIAG_SL_READONLY, 0 },

    /* --- 寄存器级外设诊断（R2.2/R2.3）：按模块分组，建表时再按通道展开 --- */
    { "bridge_int_ctrl"  , "bridge_int_ctrl" , DIAG_GRP_INT_REG , 0, diag_bridge_int_ctrl_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "node_io_int"      , "node_io_int"     , DIAG_GRP_INT_REG , 0, diag_node_io_int_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "ext_io_int"       , "ext_io_int"      , DIAG_GRP_INT_REG , 0, diag_ext_io_int_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "cross_switch"     , "cross_switch"    , DIAG_GRP_BUS_REG , 0, diag_cross_switch_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "dma"              , "dma"             , DIAG_GRP_BUS_REG , 0, diag_dma_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "pcie_conf"        , "pcie_conf"       , DIAG_GRP_BUS_REG , 0, diag_pcie_conf_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "pcie_port_conf"   , "pcie_port_conf"  , DIAG_GRP_BUS_REG , 0, diag_pcie_port_conf_reg, 0, DIAG_SL_DEV_WR, 0 },

    /* --- 接口外设寄存器：UART/SPI/I2C/CAN/PWM/GMAC/GPIO/加解密/HPET/存储接口 --- */
    { "uart"             , "uart"            , DIAG_GRP_IF_REG  , 0, diag_uart_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "spi"              , "spi"             , DIAG_GRP_IF_REG  , 0, diag_spi_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "i2c"              , "i2c"             , DIAG_GRP_IF_REG  , 0, diag_i2c_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "can"              , "can"             , DIAG_GRP_IF_REG  , 0, diag_can_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "pwm"              , "pwm"             , DIAG_GRP_IF_REG  , 0, diag_pwm_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "gmac"             , "gmac"            , DIAG_GRP_IF_REG  , 0, diag_gmac_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "gpio_node"        , "node_gpio"       , DIAG_GRP_IF_REG  , 0, diag_node_gpio_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "gpio_southbridge" , "southbridge_gpio", DIAG_GRP_IF_REG  , 0, diag_southbridge_gpio_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "crypto"           , "des"             , DIAG_GRP_IF_REG  , 0, diag_crypto_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "hpet"             , "hpet"            , DIAG_GRP_IF_REG  , 0, diag_hpet_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "sdio"             , "sdio"            , DIAG_GRP_IF_REG  , 0, diag_sdio_reg, 0, DIAG_SL_DEV_WR, 0 },
    { "emmc"             , "emmc"            , DIAG_GRP_IF_REG  , 0, diag_emmc_reg, 0, DIAG_SL_DEV_WR, 0 },

    /* --- 内存与常量区：RAM 自管分片当前位置，ROM 按片累计 CRC（R5.1/交付-2） --- */
    { "ram"              , NULL              , DIAG_GRP_RAM     , 1, slice_ram, 0, DIAG_SL_RAM_RW, 0 },
    { "rom_crc"          , NULL              , DIAG_GRP_ROM     , 1, slice_rom, 0, DIAG_SL_CRC, 0 },
};

#define ITEM_DESC_COUNT (sizeof(g_item_desc) / sizeof(g_item_desc[ 0 ]))

/* ---- 小工具 ---- */

/*
 * 安全字符串复制：最多写入 NAME_BYTES-1 个字符并补结尾 0。
 * 不用 strcpy 是因为片名来自配置/板级数据，长度不可信；这里不依赖 libc 实现。
 */
static void copy_name(char *dst, const char *src)
{
    int i = 0;
    while ((src[ i ] != '\0') && (i < (NAME_BYTES - 1)))
    {
        dst[ i ] = src[ i ];
        i++;
    }
    dst[ i ] = '\0';
}

/*
 * 生成时间片名字：单通道项保持原名，多通道项在末尾追加十进制通道号，
 * 例如 "uart" + 3 -> "uart3"。日志和状态查询靠这个名字定位具体通道。
 */
static void make_name(char *dst, const char *base, uint64_t ch, int append_ch)
{
    int  i = 0;
    char num[ 12 ];
    int  n = 0, k;

    copy_name(dst, base);
    while (dst[ i ] != '\0')
    {
        i++;
    }
    if (!append_ch)
    {
        return;
    }
    do
    {
        num[ n++ ] = (char)('0' + (int)(ch % 10));
        ch /= 10;
    } while (ch != 0);
    for (k = n - 1; (k >= 0) && (i < NAME_BYTES - 1); k--)
    {
        dst[ i++ ] = num[ k ];
    }
    dst[ i ] = '\0';
}

/*
 * 查询某外设组有多少个寄存器，用于估算该通道时间片的耗时；
 * 组不存在（换芯片后文件被删）返回 0，对应项不会建片。
 */
static uint32_t group_reg_count(const char *group)
{
    const diag_reg_group_t *grp = diag_reg_group_find(group);
    return (grp != NULL) ? grp->reg_cnt : 0;
}

/*
 * 查询外设组支持的通道数（例如 UART 可能有多个实例）。
 * 组名未注册时返回 0，建表时直接跳过该项，避免访问不存在的硬件。
 */
static uint32_t group_channels(const char *group)
{
    const diag_reg_group_t *grp = diag_reg_group_find(group);
    return (grp != NULL) ? (uint32_t)grp->channels : 0;
}

/* ---- 状态/端口访问器 ---- */

/*
 * 内部状态访问器：供 diag_kernel.c / diag_reg_diag.c / 功能诊断读取当前阶段和端口，
 * 它们不应直接引用 g_diag，保持状态只有一个写入者（本文件）。
 */
diag_phase_t diag_int_phase(void)
{
    return g_diag.phase;
}

int diag_int_ready(void)
{
    return g_diag.ready;
}

const diag_port_t *diag_int_port(void)
{
    return g_diag.port;
}

/*
 * 读取微秒时基：端口未提供 now_us 时返回 0（仅用于不在临界区计时的极简移植）。
 * 所有时间窗与耗时统计都以这里为唯一时间来源，保证主机模拟和板端行为一致。
 */
uint64_t diag_now_us(void)
{
    if ((g_diag.port == NULL) || (g_diag.port->now_us == NULL))
    {
        return 0;
    }
    return g_diag.port->now_us();
}

/*
 * 进入/退出临界区：直接转调移植层的 crit_enter/crit_exit，并原样保存中断标志。
 * 进入临界区是为了让“备份-改写-恢复”不被中断打断，同时防止其他任务同时访问诊断
 * 工作区；移植层未提供回调时退化为空操作（仅在无并发环境可用）。
 */
diag_irq_flags_t diag_crit_enter(void)
{
    if ((g_diag.port == NULL) || (g_diag.port->crit_enter == NULL))
    {
        return 0;
    }
    return g_diag.port->crit_enter();
}

void diag_crit_exit(diag_irq_flags_t flags)
{
    if ((g_diag.port == NULL) || (g_diag.port->crit_exit == NULL))
    {
        return;
    }
    g_diag.port->crit_exit(flags);
}

/*
 * 统一日志出口：把可变参数列表交给移植层 log 回调，库本身不依赖 stdio。
 * 这样板端可以接到串口/系统日志，主机模拟可以接到 stdout，也方便测试截获。
 */
void diag_log(const char *fmt, ...)
{
    va_list ap;

    if ((g_diag.port == NULL) || (g_diag.port->log == NULL))
    {
        return;
    }
    va_start(ap, fmt);
    g_diag.port->log(fmt, ap);
    va_end(ap);
}

/* ---- 写保护（diag_io.h 的 DIAG_WRITE 依赖这三个接口）----
 * 设计目的：把“运行期绝不写外设寄存器”从口头约定变成代码强制。
 *   diag_io_write_allowed()：只有初始化完成且处于 BOOT 阶段才允许写；
 *   diag_io_write_trace()  ：允许的写通过后记账，并交给实际 MMIO 写；
 *   diag_io_write_blocked()：RUN 阶段的写会被计入 wr_blocked 并打印告警，不落硬件。
 * 主机自检通过检查 blocked 计数来证明只读约束，板端也便于发现误用。
 */

/* 返回 1 表示当前允许写外设：必须已装载成功且正处于上电阶段。 */
int diag_io_write_allowed(void)
{
    return (g_diag.ready == 1) && (g_diag.phase == DIAG_PHASE_BOOT);
}

/* 记录一次合法写操作的次数（地址/宽度/值保留形参，便于以后扩展跟踪）。 */
void diag_io_write_trace(uint64_t addr, uint32_t width, uint64_t val)
{
    (void)addr;
    (void)width;
    (void)val;
    g_diag.wr_issued++;
}

/* 拦截一次运行期写：计数并输出告警，调用方不得再执行实际写操作。 */
void diag_io_write_blocked(uint64_t addr, uint32_t width, uint64_t val)
{
    g_diag.wr_blocked++;
    DIAG_LOG("diag: BLOCKED peripheral write addr=0x%lx width=%u val=0x%lx\r\n", addr, width, val);
}

/* 查询被拦截的写次数与已发出的写次数，供状态查询和回归断言使用。 */
uint64_t diag_write_blocked_count(void)
{
    return g_diag.wr_blocked;
}

uint64_t diag_write_issued_count(void)
{
    return g_diag.wr_issued;
}

/* ---- 特殊时间片实现 ---- */

static int slice_baseline_reg(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return diag_reg_baseline_capture_all();
}

static int slice_ram(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return (int)diagIntfRam(&g_diag.ram);
}

static int slice_rom(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return (int)diagIntfConstRam(&g_diag.rom);
}

/* ---- 建表 ---- */

/*
 * 建表：把静态描述表 + 功能项注册表展开成实际时间片，并生成运行顺序。
 * 处理顺序和边界：
 *   1) 先处理 g_item_desc[] 里的寄存器/内核/RAM/ROM 项；
 *   2) 外设项从组描述符取通道数，再按板级 chan_mask 只展开“板上存在且允许诊断”
 *      的通道；单通道项名字不加数字后缀；
 *   3) 估算每片耗时：外设按寄存器条数，RAM/ROM 按分片字节数，其余用静态值；
 *   4) 根据 group_mask 决定是否参与上电诊断；boot_write=0 的组即使在上电阶段也
 *      不建 boot 片，避免碰业务占用外设；运行期只有含 CYCLE_READ 项的外设组才入队；
 *   5) 最后追加功能级诊断项，必须同时满足：板级前提 present、分组被选中、
 *      ready() 返回可用；ready() 为 0 或 exec 为空则跳过，不报错；
 *   6) 超过 MAX_SLICES 返回 ERR_DIAG_PARAM，防止静态数组越界。
 * 返回 0 表示建表成功；建表本身不访问硬件寄存器。
 */
static int build_slices(void)
{
    const item_desc_t *d;
    slice_t           *s;
    uint32_t           i, regcnt, est, nch, f_cnt;
    uint64_t           ch;

    g_diag.slice_cnt = 0;
    g_diag.run_total = 0;

    for (i = 0; i < ITEM_DESC_COUNT; i++)
    {
        const diag_periph_conf_t *pc;
        uint32_t                  mask;

        /*
         * 非外设项：nch 直接取 channels，mask=1 表示总是展开；外设项则向组描述符
         * 要通道数，通道数 0 说明该组未注册（换芯片后删了文件），直接跳过。
         */
        d = &g_item_desc[ i ];
        if (d->group == NULL)
        {
            pc   = NULL;
            nch  = (uint32_t)d->channels;
            mask = 1u; /* 非外设项：单片，内部自行推进当前位置 */
        }
        else
        {
            pc  = diag_board_periph(d->group);
            nch = group_channels(d->group);
            if (nch == 0)
            {
                continue; /* src/periph/ 里没有这个组（换芯片后删掉的外设文件） */
            }
            /*
             * 板级裁剪：pc 是板级配置里的外设项；pc 为空表示板级未专门配置，
             * 此时默认展开全部通道（兼容只填运行配置、不填 board 的简单用法）。
             * chan_mask 中为 0 的位表示板上没有该通道或明确禁止诊断，不建片。
             */
            mask = (pc != NULL) ? pc->chan_mask : ((nch >= 32u) ? 0xFFFFFFFFu : ((1u << nch) - 1u));
        }

        for (ch = 0; ch < nch; ch++)
        {
            if ((mask & (1u << ch)) == 0)
            {
                continue;
            }
            if (g_diag.slice_cnt >= MAX_SLICES)
            {
                return ERR_DIAG_PARAM;
            }
            s = &g_diag.slices[ g_diag.slice_cnt ];
            (void)memset(s, 0, sizeof(*s));

            make_name(s->name, d->name, ch, (nch > 1) ? 1 : 0);
            s->grp_bit = d->grp_bit;
            s->kind    = d->kind;
            s->fn      = d->fn;
            s->arg     = ch;

            /*
             * 预计耗时：外设按“固定开销 + 寄存器条数 × 单寄存器耗时”估算；
             * RAM/ROM 按分片字节数线性折算，保证配置更大的分片时预算也随之增大；
             * 其他项（指令分片等）使用描述表里的静态估算值；最小钳到 1us，避免除零
             * 或出现 0 耗时导致窗口判断失效。
             */
            if (d->group != NULL)
            {
                regcnt    = group_reg_count(d->group);
                s->est_us = US_PER_DEV + regcnt * US_PER_REG;
            }
            else if (d->grp_bit == DIAG_GRP_RAM)
            {
                s->est_us = (g_diag.cfg.ram_bytes_per_slice * 40u) / 512u;
            }
            else if (d->grp_bit == DIAG_GRP_ROM)
            {
                s->est_us = (g_diag.cfg.rom_bytes_per_slice * 20u) / 4096u;
            }
            else
            {
                s->est_us = d->est_us;
            }
            if (s->est_us == 0)
            {
                s->est_us = 1;
            }

            /*
             * 阶段归属判断：
             *   - in_boot 先看 group_mask 是否选中，再看板级 boot_write 是否允许；
             *     boot_write=0 表示该外设被业务占用，上电阶段也不能写，所以不建 boot 片；
             *   - in_run 只对选中分组开放；boot_only 项永不进入运行期；外设组必须有
             *     CYCLE_READ 类条目才值得排进运行队列，否则每轮只是在空转。
             */
            s->in_boot = ((g_diag.cfg.group_mask & d->grp_bit) != 0) ? 1 : 0;
            /* 业务占用组：BOOT 也不做写型自检，只保留 RUN 的 CYCLE_READ 比对 */
            if ((pc != NULL) && (pc->boot_write == 0))
            {
                s->in_boot = 0;
            }
            s->in_run  = 0;
            if ((g_diag.cfg.group_mask & d->grp_bit) != 0)
            {
                if (d->boot_only)
                {
                    s->in_run = 0;
                }
                else if (d->group != NULL)
                {
                    /* 外设：表里没有 CYCLE_READ 项就不进运行序列（排进去只是空转） */
                    s->in_run = (uint8_t)diag_reg_group_has_cycle_read(d->group);
                }
                else
                {
                    s->in_run = 1;
                }
            }

            if (s->in_run)
            {
                g_diag.run_order[ g_diag.run_total ] = (uint16_t)g_diag.slice_cnt;
                g_diag.run_total++;
            }

            g_diag.view[ g_diag.slice_cnt ].name      = s->name;
            g_diag.view[ g_diag.slice_cnt ].group     = s->grp_bit;
            g_diag.view[ g_diag.slice_cnt ].kind      = s->kind;
            g_diag.view[ g_diag.slice_cnt ].boot_only = d->boot_only;
            g_diag.view[ g_diag.slice_cnt ].in_run    = s->in_run;
            g_diag.view[ g_diag.slice_cnt ].in_boot   = s->in_boot;
            g_diag.view[ g_diag.slice_cnt ].est_us    = s->est_us;

            g_diag.slice_cnt++;
        }
    }

    /*
     * 功能级诊断建片完成后，view[] 提供只读查询视图；run_order[] 是紧凑排列的
     * 运行期片下标，调度时只遍历 run_order，避免每次判断哪些片参与运行。
     */
    /* ---- 功能级诊断（src/feat/）----
       排在所有寄存器级时间片之后：先证明控制器本身读写正常，再跑一圈真实数据。
       三项门槛缺一不可：
         1) 能力协商里该功能为 present（板级前提没填够 = 缺失，不建片也不报错）；
         2) 所属分组在 cfg.group_mask 内（受总体配置裁剪）；
         3) ready() 通过（芯片层寄存器名可解析、介质钩子可用等运行期才知道的条件）。
       run_ok=0 的项会真写外设/介质，BOOT 跑完就恢复，绝不进运行序列。 */
    {
        const diag_feat_t *feats = diag_feat_list(&f_cnt);
        const diag_feat_t *f;

        for (i = 0; i < f_cnt; i++)
        {
            f = &feats[ i ];
            if (!diag_board_feat(f->feat_bit) || ((g_diag.cfg.group_mask & f->grp_bit) == 0) ||
                (f->ready == NULL) || (f->exec == NULL) || (f->ready() == 0))
            {
                continue;
            }
            if (g_diag.slice_cnt >= MAX_SLICES)
            {
                return ERR_DIAG_PARAM;
            }
            s = &g_diag.slices[ g_diag.slice_cnt ];
            (void)memset(s, 0, sizeof(*s));
            make_name(s->name, f->name, 0, 0);
            s->grp_bit = f->grp_bit;
            s->kind    = f->kind;
            s->fn      = f->exec;
            s->arg     = 0;
            s->est_us  = (f->est_us != 0) ? f->est_us : 1u;
            s->in_boot = 1;
            s->in_run  = f->run_ok;

            if (s->in_run)
            {
                g_diag.run_order[ g_diag.run_total ] = (uint16_t)g_diag.slice_cnt;
                g_diag.run_total++;
            }

            g_diag.view[ g_diag.slice_cnt ].name      = s->name;
            g_diag.view[ g_diag.slice_cnt ].group     = s->grp_bit;
            g_diag.view[ g_diag.slice_cnt ].kind      = s->kind;
            g_diag.view[ g_diag.slice_cnt ].boot_only = (s->in_run == 0) ? 1 : 0;
            g_diag.view[ g_diag.slice_cnt ].in_run    = s->in_run;
            g_diag.view[ g_diag.slice_cnt ].in_boot   = s->in_boot;
            g_diag.view[ g_diag.slice_cnt ].est_us    = s->est_us;

            g_diag.slice_cnt++;
        }
    }

    g_diag.run_pos = 0;

    /* 汇总运行期一轮的预计总耗时，供状态查询与业务评估周期占用。 */
    est = 0;
    for (i = 0; i < g_diag.run_total; i++)
    {
        est += g_diag.slices[ g_diag.run_order[ i ] ].est_us;
    }
    g_diag.st.est_total_us = est;

    return 0;
}

/* ---- 执行一个时间片 ---- */

/*
 * 执行一个时间片并记录统计信息。
 *   - 强制设置当前阶段，进入临界区前后用 now_us 计时，确保外部看到的耗时包含
 *     诊断函数本体与临界区进出开销；
 *   - 退出临界区后才做日志输出和耗时修正，尽量缩短关中断时间；
 *   - 运行期若实测耗时大于估算值，把估算值抬高，下一轮窗口预算自动收紧；
 *   - 失败时累计错误计数与最近错误码，并写一条日志，但不会在这里中断后续片
 *     （是否遇错停止由调用方按 stop_on_error 决定）；
 *   - 结束时把阶段恢复为 RUN，确保非诊断时段写保护始终处于最严格状态。
 */
static int run_slice(slice_t *s, diag_phase_t phase, uint64_t *span_us)
{
    diag_irq_flags_t flags;
    uint64_t         t0, t1;
    int              r;

    *span_us     = 0;
    g_diag.phase = phase;

    flags = diag_crit_enter();
    t0    = diag_now_us();
    r     = s->fn(s->arg, phase);
    t1    = diag_now_us();
    diag_crit_exit(flags);

    *span_us = t1 - t0;
    s->runs++;
    if (s->max_us < *span_us)
    {
        s->max_us = *span_us;
    }
    /*
     * 自适应预计耗时：建表时的 est_us 是按“寄存器条数”估的，肯定不准。
     * 用实测最大值把它抬上去，下一轮起时间窗切分就会自动收敛，
     * 不至于出现"按估算还有余量、实际却把周期挤爆"。
     */
    if ((phase == DIAG_PHASE_RUN) && (*span_us > s->est_us))
    {
        s->est_us = (uint32_t)*span_us;
    }
    if (r != 0)
    {
        s->errors++;
        s->last_err        = r;
        g_diag.st.errors++;
        g_diag.st.last_err = r;
        DIAG_LOG("diag: %s failed, err=%d (%s)\r\n", s->name, r, diag_strerror(r));
    }
    copy_name(g_diag.st.last_item, s->name);

    /* 收尾即回到 RUN：非诊断时段一律禁止库对外设写入 */
    g_diag.phase = DIAG_PHASE_RUN;

    return r;
}

/* ---- 公共接口 ---- */

/* 返回版本字符串，供应用启动日志标识库版本。 */
const char *diag_version(void)
{
    return DIAG_VERSION_STR;
}

/* 查询当前阶段；未初始化时默认值可能是 BOOT，调用前应先确认 diag_int_ready()。 */
diag_phase_t diag_phase(void)
{
    return g_diag.phase;
}

/*
 * 初始化入口：校验并分层装载配置、准备 RAM/ROM 诊断状态、展开时间片表。
 * 成败与副作用：
 *   - 先调用 diag_config_load() 做端口/配置合法性检查、默认值填充和板级能力协商，
 *     失败统一返回 ERR_DIAG_PARAM；
 *   - 初始化 RAM/ROM 参数，参数不合法分别返回 ERR_DIAG_WS_OVERLAP / ERR_DIAG_PARAM；
 *   - 重置统计与上下文，建表前把 ready 置 1 仅用于让建表流程知道配置已可用，
 *     此时并未开放任何写操作入口；
 *   - 成功返回 0，失败时不会留下半初始化状态供后续运行（ready 保持 0 或建表返回错误）。
 * 注意：本函数不访问硬件、不诊断，只做状态准备；重复调用会重建时间片并清空统计。
 */
int diag_init(const diag_port_t *port, const diag_config_t *cfg)
{
    diag_config_t local;

    /* 端口校验 + 运行参数缺省填充 + 板级配置绑定与能力协商，全部在 diag_config.c */
    if (diag_config_load(port, cfg, &local) != 0)
    {
        return ERR_DIAG_PARAM;
    }

    /* 保存配置副本与初始状态；cfg 已由 diag_config_load 填充默认值。 */
    g_diag.port          = port;
    g_diag.cfg           = local;
    g_diag.ready         = 0;
    g_diag.phase         = DIAG_PHASE_BOOT;
    g_diag.wr_blocked    = 0;
    g_diag.wr_issued     = 0;
    g_diag.round_done    = 0;
    (void)memset(&g_diag.st, 0, sizeof(g_diag.st));
    g_diag.st.inited = 1;

    /*
     * RAM/ROM 状态初始化：上电先整区扫描，所以 mode 设为 ST_INIT_MODE，
     * remainSize 指向整区长度；diagSize 来自运行配置的分片大小。
     */
    g_diag.ram.mdb.addr       = port->ram_base;
    g_diag.ram.mdb.len        = port->ram_len;
    g_diag.ram.mdb.diagSize   = local.ram_bytes_per_slice;
    g_diag.ram.mdb.remainSize = port->ram_len;
    g_diag.ram.mdb.mode       = ST_INIT_MODE;
    g_diag.ram.method         = GALPAT_MODE;
    if (diag_ram_param_check(&g_diag.ram) != 0)
    {
        return ERR_DIAG_WS_OVERLAP;
    }

    g_diag.rom.mdb.addr       = port->rom_base;
    g_diag.rom.mdb.len        = port->rom_len;
    g_diag.rom.mdb.diagSize   = local.rom_bytes_per_slice;
    g_diag.rom.mdb.remainSize = port->rom_len;
    g_diag.rom.mdb.mode       = ST_INIT_MODE;
    if (diag_rom_param_check(&g_diag.rom) != 0)
    {
        return ERR_DIAG_PARAM;
    }

    /*
     * 建表需要知道阶段归属，故 ready 在建表前置 1：此时还没有任何写入口被打开。
     * 建表成功则完成初始化；若容量不足等错误导致建表失败，调用方会收到错误码，
     * 且此时尚未执行过任何诊断，应重新装载配置后再调用。
     */
    g_diag.ready = 1;
    return build_slices();
}

/*
 * 上电全范围诊断：调用一次，按建表顺序跑完所有 in_boot 的时间片。
 *   - 阶段强制设为 BOOT，此时允许写型自检；RAM/ROM 切到整区模式；
 *   - 先复位功能诊断的滚动基准（避免重复上电时沿用上次采样导致误报）；
 *   - 每个片单独进入临界区执行，记录统计与日志；默认 stop_on_error=0 会跑完全部项，
 *     便于一次拿到完整故障清单；stop_on_error=1 时遇首个错误即停；
 *   - 即使有错误，结束后仍把 RAM 切回分片模式、阶段切回 RUN，并返回首个错误码；
 *     未初始化返回 ERR_DIAG_NOT_INIT；
 *   - boot_span_us 记录整个上电诊断耗时，供业务评估启动时间。
 */
int diag_boot_diag(void)
{
    uint64_t span, t0, t1;
    uint32_t i, f_cnt;
    int      first_err = 0;
    int      r;

    if (!g_diag.ready)
    {
        return ERR_DIAG_NOT_INIT;
    }

    /* 记录总耗时起点；RAM/ROM 均设为整区模式，准备建立完整基准。 */
    t0                = diag_now_us();
    g_diag.ram.mdb.mode = ST_INIT_MODE; /* 上电：整区扫一遍 */
    g_diag.rom.mdb.mode = ST_INIT_MODE; /* 上电：建 CRC 基准 */
    g_diag.ready      = 1;

    /* 带跨次比较状态的功能项先复位滚动基准：否则重复 init / 二次上电会拿上一轮的
       采样做差，报出与硬件无关的偏差（主机自检里连续跑多块板正是这种情况）。 */
    {
        const diag_feat_t *feats = diag_feat_list(&f_cnt);

        for (i = 0; i < f_cnt; i++)
        {
            if (feats[ i ].reset != NULL)
            {
                feats[ i ].reset();
            }
        }
    }

    /* 逐片执行上电项：in_boot=0 的片（被配置屏蔽或业务占用）直接跳过。 */
    for (i = 0; i < g_diag.slice_cnt; i++)
    {
        if (!g_diag.slices[ i ].in_boot)
        {
            continue;
        }
        r = run_slice(&g_diag.slices[ i ], DIAG_PHASE_BOOT, &span);
        if (r != 0)
        {
            if (first_err == 0)
            {
                first_err = r;
            }
            if (g_diag.cfg.stop_on_error)
            {
                break;
            }
        }
    }

    /* 上电写型自检全部结束后重采一次周期基准：表项基准 reg->value 若只靠队首的
     * reg_baseline 片，采集时刻与外设写测试/恢复之间存在间隔，板端实测（2026-12）
     * 出现过基准与运行期首读不一致的持续误报。以"上电诊断收尾时的真实寄存器状态"
     * 为运行期基准，真实故障仍由上电阶段上报，运行期只负责发现其后的漂移。 */
    (void)diag_reg_baseline_capture_all();

    /* 全量之后 RAM 转入分片模式，当前位置复位；此后阶段固定为 RUN，写保护生效。 */
    g_diag.ram.mdb.mode       = ST_CYCLE_MODE;
    g_diag.ram.mdb.remainSize = g_diag.ram.mdb.len;
    g_diag.phase              = DIAG_PHASE_RUN;

    t1                   = diag_now_us();
    g_diag.st.boot_span_us = t1 - t0;

    return first_err;
}

/*
 * 运行期推进入口：每次调用在 window_us 时间窗内执行尽可能多的只读时间片。
 * 规则与边界：
 *   - 未初始化返回 ERR_DIAG_NOT_INIT；没有运行期片时直接返回 0；
 *   - 每片都按 run_order 顺序执行，确保一轮内所有项恰好覆盖一次；
 *   - 第一个片无条件执行（即使估算已超窗），保证每轮都有进展，防止永远卡住；
 *     之后若“已耗时 + 下一片估算耗时 > window_us”就停止，把剩余片留给下次调用；
 *   - 一轮走完时复位 run_pos、置 round_done 并累加 rounds，然后立即返回，
 *     不在一个调用里连刷多轮；
 *   - 每次调用统计 last_span_us/max_span_us；超过 window_us 时 overrun 加 1，
 *     如实反映而不是隐去，供业务调整窗口或拆分大项；
 *   - 返回本次调用遇到的第一个错误码（无错误为 0），错误详情由 run_slice 记录。
 * 硬性前提：运行期不会写任何外设寄存器，所有片都通过只读路径或写保护拦截验证。
 */
int diag_run_step(void)
{
    uint64_t t_start, t_now, span;
    slice_t *s;
    int      r, first_err = 0;
    int      executed = 0;

    if (!g_diag.ready)
    {
        return ERR_DIAG_NOT_INIT;
    }
    if (g_diag.run_total == 0)
    {
        return 0;
    }

    /* 每次进入都明确设为运行阶段，重置本轮“完成”标记，记录时间窗起点。 */
    g_diag.phase      = DIAG_PHASE_RUN;
    g_diag.round_done = 0;
    t_start           = diag_now_us();

    while (g_diag.run_pos < g_diag.run_total)
    {
        s = &g_diag.slices[ g_diag.run_order[ g_diag.run_pos ] ];

        /*
         * 时间窗控制：先看下一片是否装得下。第一个片无条件执行，避免因估算偏大
         * 或 window_us 配置过小导致永远不推进；从第二个片起按估算耗时收口。
         */
        if (executed != 0)
        {
            t_now = diag_now_us();
            if (((t_now - t_start) + s->est_us) > g_diag.cfg.window_us)
            {
                break;
            }
        }

        /* 真正执行一个时间片；内部会进出临界区并记录单片耗时。 */
        r = run_slice(s, DIAG_PHASE_RUN, &span);
        g_diag.run_pos++;
        executed++;
        if (r != 0)
        {
            first_err = r;
            if (g_diag.cfg.stop_on_error)
            {
                break;
            }
        }
        if (g_diag.run_pos >= g_diag.run_total)
        {
            /* 一轮走完：复位当前位置并返回，不在一次调用里连刷多轮 */
            g_diag.run_pos    = 0;
            g_diag.round_done = 1;
            g_diag.st.rounds++;
            break;
        }
    }

    /*
     * 收尾统计：记录本次调用耗时和当前位置位置，供状态查询判断是否超窗、
     * 是否完成一轮以及下一轮从哪片继续。
     */
    t_now                  = diag_now_us();
    span                   = t_now - t_start;
    g_diag.st.slice_pos    = g_diag.run_pos;
    g_diag.st.slice_total  = g_diag.run_total;
    g_diag.st.round_done   = g_diag.round_done;
    g_diag.st.last_span_us = span;
    if (g_diag.st.max_span_us < span)
    {
        g_diag.st.max_span_us = span;
    }
    if (span > g_diag.cfg.window_us)
    {
        g_diag.st.overrun++;
    }

    return first_err;
}

/* 复制当前运行统计到调用方结构体；传入空指针时安全返回。 */
void diag_run_status(diag_run_stat_t *st)
{
    if (st == NULL)
    {
        return;
    }
    *st = g_diag.st;
}

/*
 * 批量查询每个时间片的执行次数、错误次数、最近错误码与最大耗时。
 * out 数组由调用方提供，最多写 max 项；count 返回实际写入数量；未初始化或参数
 * 非法返回 ERR_DIAG_PARAM。查询本身不修改调度状态，可在任意任务中调用。
 */
int diag_item_stats(diag_item_stat_t *out, int max, int *count)
{
    int i, n = 0;

    if ((out == NULL) || (max <= 0) || !g_diag.ready)
    {
        return ERR_DIAG_PARAM;
    }
    for (i = 0; (i < (int)g_diag.slice_cnt) && (n < max); i++)
    {
        out[ n ].name     = g_diag.slices[ i ].name;
        out[ n ].runs     = g_diag.slices[ i ].runs;
        out[ n ].errors   = g_diag.slices[ i ].errors;
        out[ n ].last_err = g_diag.slices[ i ].last_err;
        out[ n ].max_us   = g_diag.slices[ i ].max_us;
        n++;
    }
    if (count != NULL)
    {
        *count = n;
    }
    return 0;
}

/* 按索引查询单个时间片统计；越界或未初始化返回 ERR_DIAG_PARAM。 */
int diag_item_stat_at(uint32_t idx, diag_item_stat_t *out)
{
    const slice_t *s;

    if ((out == NULL) || !g_diag.ready || (idx >= g_diag.slice_cnt))
    {
        return ERR_DIAG_PARAM;
    }
    s = &g_diag.slices[ idx ];
    out->name     = s->name;
    out->runs     = s->runs;
    out->errors   = s->errors;
    out->last_err = s->last_err;
    out->max_us   = s->max_us;
    return 0;
}

/*
 * 返回时间片只读视图首地址，n 输出有效条目数；未初始化时 n=0。
 * 视图内容在 diag_init() 建表后固定不变，调用方只读使用，不能修改内部数组。
 */
const diag_item_info_t *diag_item_table(uint32_t *n)
{
    if (n != NULL)
    {
        *n = g_diag.ready ? g_diag.slice_cnt : 0;
    }
    return g_diag.view;
}
