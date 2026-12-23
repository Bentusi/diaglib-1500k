/****************************************************************################################**
 * Filename:   diag_ddr_ecc.c
 * Purpose:    LS2K1500 内存控制器 ECC 错误计数寄存器表。
 *             本组只为"功能级 DDR ECC 诊断"（src/feat/diag_feat_ecc.c）提供寄存器名，
 *             不做寄存器级读写自检：ECC 计数寄存器是只读统计量，写它没有诊断意义，
 *             真正的判定在于"两次采样之间计数是否增长、是否出现不可纠错错误"。
 *
 *             为什么整组都带 UNCONFIRMED：
 *               LS2K1500 的 ECC 计数/状态寄存器在内存控制器配置空间里，具体偏移与位序
 *               在[待手册核对]之前不能当成事实写进库。带 UNCONFIRMED 的表项：
 *                 - 寄存器级诊断（peripheral_diag）完全跳过，不会拿猜的偏移去戳硬件；
 *                 - diag_reg_addr()/diag_reg_lookup() 按"没有这条寄存器"处理，
 *                   因此 ECC 功能诊断自动禁用、在能力清单里记为 absent（缺失 ≠ 诊断错误）。
 *               手册核对无误后：去掉本文件的 UNCONFIRMED 即生效；
 *               主机模拟则由 port/host/sim/sim_memc.c 自己 diag_reg_confirm() 认领它仿真的那几条。
 *
 *             对硬件/系统的设计要求（写在这里，业主与硬件同事据此核对）：
 *               1) DDR 颗粒必须带 ECC 位（x72 连接方式），且 bootloader 内存训练时使能了 ECC，
 *                  否则计数器恒为 0，本项诊断没有意义。
 *               2) ECC 计数/状态寄存器在上电后必须可读（不被 bootloader 关掉 ECC 校验、
 *                  不在 power-gated 域内）。
 *               3) 计数寄存器为"累计值"还是"写清零"需要手册确认：
 *                  本诊断按累计值处理（只比较增量），若实际是写清零语义，
 *                  需在功能项里补一次清零，属于库侧改动，不影响本表。
 *               4) 若板上 ECC 计数段基址与芯片层默认不同（不同 BIOS/PCU 映射），
 *                  由板级配置 diag_ecc_conf_t.cnt_base 覆盖，本文件不写死。
 * 合同需求:   R5.2 DDR ECC 计数/状态寄存器表（整组 UNCONFIRMED，手册核对前任何引擎都不访问）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "diag_groups.h"

/* [待手册核对] LS2K1500 内存控制器 ECC 寄存器段的默认基址。
   宁可为 0（表示"芯片层给不出默认基址"）也不要填一个没核对过的地址：
   基址为 0 时 diag_reg_addr() 返回 0，功能项自动禁用并给出日志。
   核对后填入真实基址，或由板级配置 ecc->cnt_base 覆盖。 */
#define DDR_ECC_DEF_BASE (0ull)

/* 偏移同样按[待手册核对]处理，整组 UNCONFIRMED，所以这里的数值在核对前不会被访问。
   命名按语义而非手册寄存器名，换芯片时功能项不用改：
     err_cnt   —— 可纠错错误（CE）累计计数
     uncorr_cnt—— 不可纠错错误（UE）累计计数
     err_addr  —— 最近一次出错地址
     status    —— 错误类型/溢出/多比特标志 */
static reg_t ddr_ecc_reg[] = {
    {"ecc_err_cnt", 0x00000000, 0x0000, 0x00000000ffffffff, 32, NO_NEED_DIAG | UNCONFIRMED, 0},
    {"ecc_uncorr_cnt", 0x00000000, 0x0004, 0x00000000ffffffff, 32, NO_NEED_DIAG | UNCONFIRMED, 0},
    {"ecc_err_addr", 0x00000000, 0x0008, 0x00000000ffffffff, 32, NO_NEED_DIAG | UNCONFIRMED, 0},
    {"ecc_status", 0x00000000, 0x000c, 0x00000000000000ff, 32, NO_NEED_DIAG | UNCONFIRMED, 0},
};
#define DDR_ECC_REG_SIZE (sizeof(ddr_ecc_reg) / sizeof(ddr_ecc_reg[ 0 ]))

static uint64_t ddr_ecc_base(uint64_t ch)
{
    (void)ch;
    return DDR_ECC_DEF_BASE;
}

/* 芯片层默认基址（0 = 芯片层未确认，需板级配置 ecc->cnt_base 覆盖） */
uint64_t diag_ddr_ecc_base(void)
{
    return DDR_ECC_DEF_BASE;
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_ddr_ecc = GRP("ddr_ecc", 1, ddr_ecc_base, ddr_ecc_reg, DDR_ECC_REG_SIZE);
