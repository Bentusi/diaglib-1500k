/****************************************************************################################**
 * Filename:   diag_ddr_ecc.c
 * Purpose:    LS2K1500 内存控制器 ECC 错误计数寄存器表（已按《龙芯2K1500处理器用户手册 V1.0》
 *             §12.6/§12.7 核对建表）。
 *             本组只为"功能级 DDR ECC 诊断"（src/feat/diag_feat_ecc.c）提供寄存器名，
 *             不做寄存器级读写自检：ECC 计数寄存器是只读统计量，写它没有诊断意义，
 *             真正的判定在于"两次采样之间计数是否增长、是否出现不可纠错错误"。
 *
 *             手册核对结论（V1.0 §12.7 表 12-2，基址 0x1fe00000 或 0x3ff00000 两个视图）：
 *               mc_ecc_set    0x0600  [33:32] ECC 相关功能使能、[5:0] 中断使能、
 *                                     [21:16] 中断向量（RO）——本库用 [33:32]==3 作为
 *                                     "bootloader 已使能 ECC"的硬件侧证据；
 *               mc_ecc_cnt    0x0610  [15:8]  一位错（CE）累计次数（RO）、
 *                                     [23:16] 两位错（UE）累计次数（RO）、[7:0] 中断阈值；
 *               mc_ecc_cs_cnt 0x0618  [7:0] CS0、[15:8] CS1 出现 ECC 校验错的次数（RO）。
 *             CE/UE 是同一 64 位寄存器里的两个字段，本表按字段拆成两条描述项（同地址
 *             0x0610、不同 mask），功能层读取后各自右移成计数值。
 *             注意 §12.6：ECC 功能只在 32 位内存模式下可用——板级 ecc->present=1 的
 *             前提是 DDR 按 x72（32 位数据 + 8 位校验）连接且训练时使能。
 *
 *             对硬件/系统的设计要求（写在这里，业主与硬件同事据此核对）：
 *               1) DDR 颗粒必须带 ECC 位（x72 连接方式），且 bootloader 内存训练时使能了
 *                  ECC（mc_ecc_set[33:32] 全置起），否则功能项按"前提不足"禁用并给出日志。
 *               2) 计数为累计值、只读；本诊断只比较两次采样的增量。
 *               3) 若板上 ECC 观测段基址与芯片层默认不同（不同 BIOS/PCU 映射），
 *                  由板级配置 diag_ecc_conf_t.cnt_base 覆盖，本文件只提供默认视图。
 * 合同需求:   R5.2 DDR ECC 计数/状态寄存器表（手册 V1.0 §12.7 核对建表）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "diag_groups.h"

/* 芯片层默认基址：node 段系统配置寄存器视图（手册 §12.7，0x3ff00000 为等价别名视图）。 */
#define DDR_ECC_DEF_BASE TO_UNCAC(0x1fe00000ULL)

/* 表项按字段拆分：addr 为手册偏移，mask 保留字段原位置（读取后由功能层右移对齐）。 */
static reg_t ddr_ecc_reg[] = {
    {"mc_ecc_set", 0x0000000300000000ULL, 0x0600, 0x0000000300000000ULL, 64, NO_NEED_DIAG, 0}, /* ECC 使能证据位，功能层做前提检查 */
    {"mc_ecc_ce", 0x0000000000000000ULL, 0x0610, 0x000000000000ff00ULL, 64, NO_NEED_DIAG, 0},  /* [15:8]  一位错累计 */
    {"mc_ecc_ue", 0x0000000000000000ULL, 0x0610, 0x0000000000ff0000ULL, 64, NO_NEED_DIAG, 0},  /* [23:16] 两位错累计 */
    {"mc_ecc_cs_cnt", 0x0000000000000000ULL, 0x0618, 0x000000000000ffffULL, 64, NO_NEED_DIAG, 0},
};
#define DDR_ECC_REG_SIZE (sizeof(ddr_ecc_reg) / sizeof(ddr_ecc_reg[ 0 ]))

static uint64_t ddr_ecc_base(uint64_t ch)
{
    (void)ch;
    return DDR_ECC_DEF_BASE;
}

/* 芯片层默认基址（板级配置 ecc->cnt_base 非 0 时优先覆盖） */
uint64_t diag_ddr_ecc_base(void)
{
    return DDR_ECC_DEF_BASE;
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_ddr_ecc = GRP("ddr_ecc", 1, ddr_ecc_base, ddr_ecc_reg, DDR_ECC_REG_SIZE);
