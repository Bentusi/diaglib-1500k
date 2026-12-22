/**************************************************************************************************
 * Filename:   diag_kernel.c
 * Purpose:    CPU 侧诊断项实现。
 * Source:     取自 src/diag/diagnostic.c 的 diagIntfKernel / diagIntfReg / diagIntfConfReg
 *             与 11 个 inst_* 包装函数。
 * Change:     1) 原 diag_type_t 把"诊断类别"和"指令类别"两套枚举塞进同一个类型，
 *                KERNEL_DIAG 与 INST_ARITHMETIC 同为 0，字段 diag_type 无法区分二者；
 *                这里拆成调度表的 group 与指令下标，不再复用该枚举。
 *             2) 原 diagIntfClock() 在头文件里声明但全工程无定义（死声明），本库不提供。
 *             3) 原 inst_barrier() 直接 return 0、inst_diag.S 里没有对应实现，
 *                本库不再摆一个永远通过的假项，改为在清单里标注 barrier 未实现。
 *             4) 原 diagIntfKernel() 的循环变量 ret 在表为空时会被未初始化返回；
 *                同时"关闭全局中断"的注释掉的代码已删，临界区由调度器统一负责。
 *             5) 文件内的 udelay()（依赖 drdtime）移除：延时属于移植层能力，
 *                诊断库不该自己实现一份，也不该在运行期忙等。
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

/* 指令类 -> 汇编入口。顺序必须与 diag_inst_names 一致 */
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

int diag_item_gen_reg(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return (__gen_reg_diag() != 0) ? ERR_REG : 0;
}

int diag_item_inst(uint64_t arg, diag_phase_t phase)
{
    (void)phase; /* 指令诊断与阶段无关：纯 CPU 操作，不触碰任何外设 */
    if (arg >= DIAG_INST_SLICES)
    {
        return ERR_DIAG_PARAM;
    }
    return (g_inst_map[ arg ].entry() != 0) ? g_inst_map[ arg ].err : 0;
}

int diag_item_conf_reg(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return (__conf_reg_diag() != 0) ? ERR_CONF_REG : 0;
}

/*
 * 基线采集。原工程把它叫 diagIntfSaveConfRegInit()，语义就是"上电先把实测值当期望值"，
 * 因为 2K1500 的配置寄存器会被 bootloader/ fuse 改写，手册初值不可信。
 * 只读外设，不做任何写操作，所以运行阶段也可调用（但默认只在 BOOT 建一次基线）。
 */
int diag_item_conf_reg_baseline(uint64_t arg, diag_phase_t phase)
{
    (void)arg;
    (void)phase;
    return (int)__update_conf_reg();
}
