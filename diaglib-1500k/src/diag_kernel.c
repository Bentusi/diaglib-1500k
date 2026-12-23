/**************************************************************************************************
 * Filename:   diag_kernel.c
 * Purpose:    CPU 侧诊断项的 C 语言包装与分派层。
 *
 * 需求牵引：
 *   - R3.1 指令集诊断：要求用 LoongArch 的算术、逻辑、移位、位操作、转移等各类指令
 *     实际做运算，并与预期结果比对，发现处理器执行单元或译码错误。真实指令序列在
 *     src/asm/inst_diag.S 中，本文件只负责“把调度器给的时间片编号翻译成对应的汇编
 *     入口和错误码”，使调度器不需要认识汇编符号。
 *   - R2.1 CPU 寄存器诊断：通用寄存器和浮点寄存器能否按位写入并读回，由
 *     __gen_reg_diag() 完成，本文件同样只做返回值到错误码的转换。
 *   - R2.1 芯片配置寄存器诊断：由 __conf_reg_diag() 逐项比对，并由
 *     __update_conf_reg() 在上电时采集实测基准。
 *
 * 为什么拆分在本文件而不是直接让汇编返回错误码：
 *   汇编里比较失败只知道“这一组指令/寄存器出错”，不便于统一管理错误码；由 C 层
 *   维护“指令类别下标 -> 入口函数 + 错误码”的静态映射表，新增/调整指令类只改表，
 *   调度器里的时间片描述保持不变。映射顺序必须与 diag_kernel.h 的 DIAG_INST_* 及
 *   diag_inst_names、src/asm/inst_diag.S 的入口顺序完全一致。
 *
 * 历史改动说明（为什么和原工程不同）：
 *   1) 原 diag_type_t 把“诊断类别”和“指令类别”两套枚举塞进同一个类型，KERNEL_DIAG
 *      与 INST_ARITHMETIC 同为 0，字段 diag_type 无法区分二者；这里拆成调度表的
 *      group 与指令下标，不再复用该枚举。
 *   2) 原 diagIntfClock() 在头文件里声明但全工程无定义（死声明），本库不提供。
 *   3) 原 inst_barrier() 直接 return 0、inst_diag.S 里没有对应实现，本库不再保留
 *      一个永远通过的假项，改为在清单里标注 barrier 未实现，避免“看起来覆盖了”。
 *   4) 原 diagIntfKernel() 的循环变量 ret 在表为空时可能未初始化返回；这里改为
 *      每条路径都有明确返回值。
 *   5) 临界区和延时统一由调度器/移植层负责：本文件不再自己关中断，也不调用
 *      udelay，诊断库不依赖具体板级时基实现。
 *
 * 限制条件：
 *   - 指令诊断与通用寄存器诊断会占用 t0~t8、a0 等暂存寄存器，依赖调度器把每个
 *     时间片完整包在临界区内，不能由业务直接跨中断调用；
 *   - 浮点指令诊断要求工程允许使用 FPU；若目标板编译选项/硬件禁用了浮点单元，
 *     应由调度配置关闭对应分组或由 ready 条件排除，不能强行执行。
 * 合同需求:   R3.1 指令集诊断分派（算术/逻辑/移位/位操作/转移）+ R2.1 CPU 通用与状态寄存器复位值比对
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include <stdint.h>

#include "diag_kernel.h"
#include "inst_diag.h"
#include "gen_reg_diag.h"
#include "conf_reg.h"
#include "errno_diag.h"
#include "diag_internal.h"

const char *const diag_inst_names[ DIAG_INST_SLICES ] = {
    "inst_arithmetic",
    "inst_shift",
    "inst_bitwise",
    "inst_branch",
    "inst_normal_mem_access",
    "inst_bounds_check_mem_access",
    "inst_atomic_mem_access",
    "inst_crc_check",
    "inst_misc",
    "inst_float_arithmetic",
};

/*
 * 指令类 -> 汇编入口与错误码映射表。
 * 数组下标就是 diag_kernel.h 里的 DIAG_INST_* 编号，调度器把下标作为 arg 传进来；
 * 顺序必须与 diag_inst_names 以及 inst_diag.S 的入口顺序一致，否则会把“移位出错”
 * 报成“算术出错”。每一项的汇编函数返回 0 表示该类全部用例通过，非 0 表示有指令
 * 计算结果与预期常量不一致。
 */
static const struct
{
    uint64_t (*entry)(void);
    int      err;
} g_inst_map[ DIAG_INST_SLICES ] = {
    { __inst_arithmetic, ERR_ARITHETIC },
    { __inst_shift, ERR_SHIFT },
    { __inst_bitwise, ERR_BITWISE },
    { __inst_branch, ERR_BRANCH },
    { __inst_normal_mem_access, ERR_NORMAL_MEM_ACCESS },
    { __inst_bounds_check_mem_access, ERR_BOUNDS_CHECK_MEM_ACCESS },
    { __inst_atomic_mem_access, ERR_ATOMIC_MEM_ACCESS },
    { __inst_crc_check, ERR_CRC_CHECK },
    { __inst_misc, ERR_MISC },
    { __inst_float_arithmetic, ERR_FLOAT_ARITHMETIC },
};

/*
 * 通用寄存器诊断：把汇编返回值 0/1 归一成 ERR_REG 或 0。
 * arg 与 phase 未使用：通用寄存器检查纯 CPU 操作，不区分上电/运行阶段，也不查外设。
 */
int diag_item_gen_reg(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return (__gen_reg_diag() != 0) ? ERR_REG : 0;
}

/*
 * 单类指令诊断：arg 为指令类下标（DIAG_INST_*）。
 * 下标越界返回 ERR_DIAG_PARAM，而不是误跑到数组外；对应汇编入口返回非 0 时
 * 上报该类的专属错误码，便于报告区分算术/移位/位操作/分支/访存/浮点等问题。
 * phase 不参与判断：指令检查不触碰外设寄存器，运行期执行同样是只读安全的。
 */
int diag_item_inst(uint64_t arg, diag_phase_t phase)
{
    (void)phase; /* 指令诊断与阶段无关：纯 CPU 操作，不触碰任何外设 */
    if (arg >= DIAG_INST_SLICES)
    {
        return ERR_DIAG_PARAM;
    }
    return (g_inst_map[ arg ].entry() != 0) ? g_inst_map[ arg ].err : 0;
}

/*
 * 芯片配置寄存器比对：把汇编返回值归一成 ERR_CONF_REG 或 0。
 * 底层 __conf_reg_diag() 只执行读操作，运行阶段可以安全重复执行，用于发现
 * bootloader 配置被业务误改造成的漂移（R2.3 的配置监测范围）。
 */
int diag_item_conf_reg(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return (__conf_reg_diag() != 0) ? ERR_CONF_REG : 0;
}

/*
 * 基准采集。原工程把它叫 diagIntfSaveConfRegInit()，语义就是"上电先把实测值当期望值"，
 * 因为 2K1500 的配置寄存器会被 bootloader/ fuse 改写，手册初值不可信。
 * 只读外设，不做任何写操作，所以运行阶段也可调用（但默认只在 BOOT 建一次基准）。
 */
int diag_item_conf_reg_baseline(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return (int)__update_conf_reg();
}
