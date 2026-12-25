/****************************************************************################################**
 * Filename:   diag_hpet.c
 * Purpose:    LS2K1500 HPET 寄存器诊断：只读比对，不停表、不改比较值。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R10.1 HPET 控制器配置自检（main_counter/comparator 不参与写型自检，见本表注释）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

/* hpet寄存器描述
 * CYCLE_READ 项：general_cap_id 是只读能力/版本号（最硬的基准），
 * general_config 与 timer*_config 为初始化后固定的配置位；
 * main_counter 与 comparator 持续计数/被业务装载，整条不比对。
 *   main_counter 标 NO_NEED_DIAG 而不是 READ_WRITE：计数器是硬件在推的，写进去立刻被覆盖，
 *   "写模板回读"在任何真机上都不可能通过；它是否真的在走数由功能级 feat_hpet_cmp 负责证明。
 *   comparator 属 KEEP_RO：写了会打歪业务定时器，且装载值本身随定时周期变化，不可比对。 */
static reg_t hpet_reg[] = {
    {"general_cap_id", 0x0000000000142203, 0x0000, 0xffffffffffff3fff, 64, INIT_VALUE | CYCLE_READ, 0},
    {"general_config", 0x0000000000000000, 0x0010, 0x0000000000000001, 64, READ_WRITE | CYCLE_READ, 0}, /* bit0 ENABLE_CNF 是环境状态：引导可能没置（2026-12 板测计数器冻结即此因），feat_hpet BOOT 阶段自愈置 1，故去掉写死的 INIT 比对；运行期由收尾重采基线查漂移 */
    {"general_int_sts", 0x0000000000000000, 0x0020, 0x0000000000000007, 64, NO_NEED_DIAG, 0},
    {"main_counter", 0x0000000000000000, 0x00F0, 0x00000000ffffffff, 64, NO_NEED_DIAG, 0},
    {"timer0_config", 0x0000000000000010, 0x0100, 0x000000000000017e, 64, INIT_VALUE | CYCLE_READ, 0},
    {"timer0_comparator", 0x0000000000000000, 0x0108, 0x00000000ffffffff, 64, KEEP_RO, 0},
    {"timer1_config", 0x0000000000000000, 0x0120, 0x000000000000017e, 64, INIT_VALUE | CYCLE_READ, 0},
    {"timer1_comparator", 0x0000000000000000, 0x0128, 0x00000000ffffffff, 64, KEEP_RO, 0},
    {"timer2_config", 0x0000000000000000, 0x0140, 0x000000000000017e, 64, INIT_VALUE | CYCLE_READ, 0},
    {"timer2_comparator", 0x0000000000000000, 0x0148, 0x00000000ffffffff, 64, KEEP_RO, 0},
};
#define HPET_REG_SIZE (sizeof(hpet_reg) / sizeof(hpet_reg[ 0 ]))

static uint64_t hpet_base(uint64_t ch)
{
    (void)ch;
    return (uint64_t)(PCI_ADDR(2, 0) + 0x40000ULL);
}
/*
 * HPET 寄存器诊断：只读比对，不停表、不改比较值。
 * 注意本库的定时/超时都走移植层 now_us()，不依赖 HPET，因此该项可安全禁用。
 */

int diag_hpet_reg(uint64_t ch, diag_phase_t phase)
{
    return diag_map_reg_err(peripheral_diag(hpet_base(ch), hpet_reg, HPET_REG_SIZE, phase), ERR_HPET_REG_INIT_VAL,
                            ERR_HPET_REG_WR);
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_hpet = GRP("hpet", 1, hpet_base, hpet_reg, HPET_REG_SIZE);
