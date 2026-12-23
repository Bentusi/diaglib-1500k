#ifndef __DIAG_GROUPS_H__
#define __DIAG_GROUPS_H__

/**************************************************************************************************
 * Filename:   diag_groups.h
 * Purpose:    库内部头：寄存器组描述符的构造宏 + 各外设文件导出的组符号 + 错误码归一入口。
 *             一个物理外设一个 .c（src/periph/），组描述符由该外设自己定义，
 *             注册表只在 src/diag_reg_groups.c 里按顺序引用一次。
 **************************************************************************************************/

#include "peripheral_reg.h"

/* 常规组：无模式切换视图 */
#define GRP(nm, ch_max, fn, tbl, size)                                                                                   \
    {                                                                                                                    \
        nm, (ch_max), (fn), (tbl), (size), NULL, 0, 0, 0                                                                 \
    }

/* 模式切换视图组：与 alt_of 同基址，靠 mode_off 寄存器的 mode_mask 位切到本组视图。
   CAN 的扩展模式、UART 的分频寄存器（DLAB）都属于这一类——同一段偏移在两种模式下
   指向完全不同的寄存器，诊断前必须先把模式切过去、切回来。
   注意：基准快照按普通偏移直读、不切模式，所以模式切换视图的表不要标 CYCLE_READ。 */
#define GRP_ALT(nm, ch_max, fn, tbl, size, src, moff, mmask, mval)                                                       \
    {                                                                                                                    \
        nm, (ch_max), (fn), (tbl), (size), src, (moff), (mmask), (mval)                                                  \
    }

/*
 * 把通用寄存器诊断引擎返回的 ERR_TYPE_* 位组合翻译成具体外设的错误码。
 * ret 是 peripheral_diag() 的位图结果（可能同时置多个位），判定优先级为：
 *   初值不符 -> err_init；读写模板/只读位不符 -> err_wr；运行期基准漂移 -> err_wr；
 *   表宽度定义错误 -> ERR_BIT_WIDTH；全部正常 -> 0。
 * 之所以在外设文件里再包一层映射，而不是让引擎直接知道外设名，是为了让引擎与
 * 具体外设解耦：换芯片只换 src/periph/ 下的文件和这里的 extern 声明。
 */
int diag_map_reg_err(int ret, int err_init, int err_wr);

/* ---- 各外设文件导出的寄存器组 ---- */

extern const diag_reg_group_t diag_grp_dma;
extern const diag_reg_group_t diag_grp_bridge_int_ctrl;
extern const diag_reg_group_t diag_grp_node_io_int;
extern const diag_reg_group_t diag_grp_ext_io_int;
extern const diag_reg_group_t diag_grp_cross_switch;
extern const diag_reg_group_t diag_grp_can;
extern const diag_reg_group_t diag_grp_can_extended;
extern const diag_reg_group_t diag_grp_node_gpio;
extern const diag_reg_group_t diag_grp_southbridge_gpio;
extern const diag_reg_group_t diag_grp_des;
extern const diag_reg_group_t diag_grp_aes;
extern const diag_reg_group_t diag_grp_pcie_conf;
extern const diag_reg_group_t diag_grp_pcie_port_conf;
extern const diag_reg_group_t diag_grp_spi;
extern const diag_reg_group_t diag_grp_uart;
extern const diag_reg_group_t diag_grp_uart_clk;
extern const diag_reg_group_t diag_grp_sdio;
extern const diag_reg_group_t diag_grp_emmc;
extern const diag_reg_group_t diag_grp_hpet;
extern const diag_reg_group_t diag_grp_i2c;
extern const diag_reg_group_t diag_grp_pwm;
extern const diag_reg_group_t diag_grp_gmac;
extern const diag_reg_group_t diag_grp_ddr_ecc;

#endif /* __DIAG_GROUPS_H__ */
