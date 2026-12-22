# --------------------------------------------------------------------------------------------------
# 合同需求:   R2.1 / R2.2：芯片配置寄存器遍历引擎（与 conf_reg.h 的 44 项/104 字节布局由编译期断言绑定）
#             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
# --------------------------------------------------------------------------------------------------
#include "diag_asm.h"
#include "regdef.h"

#define	PRINTSTR(x) \
 	.section .rodata;98: .asciz x; .text; la a0, 98b; bl stringserial;

#define REG_NAME_OFF        (0)
#define REG_DEFAULTV_OFF    (64)
#define REG_ADDR_OFF        (REG_DEFAULTV_OFF + 8)
#define REG_MASK_OFF        (REG_ADDR_OFF + 8)
#define REG_NEEDDIAG_OFF    (REG_MASK_OFF + 8)
#define REG_SIZE            (REG_NEEDDIAG_OFF + 8 + 8)

.text
LEAF(__conf_reg_diag)
.global __conf_reg_diag;
__conf_reg_diag:
    addi.d sp, sp, -8
    st.d s0, sp, 0
    move s0, zero

    li.d t8, 0 //默认返回值0
    move t7, ra //备份ra
    la t0, ls2k1500_conf_reg;
    li.w t4, 0;
    li.w t5, 44;
    //for(int i = 0; i < 44; i++)
diag_loop:
    ld.d t3, t0, REG_NEEDDIAG_OFF;  // need_diag
    beqz t3, diag_next //不需要诊断当前寄存器
    addi.d t1, t0, REG_NAME_OFF;  // NAME
    ld.d t3, t0, REG_ADDR_OFF;  // addr
    li.d t2, 0x8000000000000000;//TO_UNCAC(0)=0x8000000000000000
    or t3, t3, t2;
    ld.d t2, t3, 0;  // value
    ld.d t6, t0, REG_MASK_OFF; // mask
    and t2, t2, t6;  // value &= mask
    ld.d t3, t0, REG_DEFAULTV_OFF;  // defaultv
    and t3, t3, t6;  // defaultv &= mask
    beq t2, t3, diag_next; // if(i != 44) i++

dbg_msg:
    li.d t8, 1 // 错误返回值
    move a0, t1
    //bl stringserial
	//PRINTSTR(" value is:")
    move a0, t2
    //bl hexserial64
	//PRINTSTR(" ,config reg diagnostic failed.\r\n")

diag_next:
    addi.d t4, t4, 1;   // i++
    addi.d t0, t0, REG_SIZE;  // 获取下一个寄存器结构体首地址
    bne t4, t5, diag_loop;

diag_exit:
    ld.d s0, sp, 0
    addi.d sp, sp, 8
    move a0, t8;
    move ra, t7 //还原ra
    jirl zero, ra, 0;
END(__conf_reg_diag)

LEAF(__update_conf_reg)
.global __update_conf_reg;
__update_conf_reg:
    move t7, ra //备份ra
    la t0, ls2k1500_conf_reg;
    li.w t4, 0;
    li.w t5, 44;
    //for(int i = 0; i < 44; i++)
update_loop:
    ld.d t3, t0, REG_NEEDDIAG_OFF;  // need_diag
    beqz t3, update_next //不需要诊断当前寄存器
    ld.d t3, t0, REG_ADDR_OFF;  // addr
    li.d t2, 0x8000000000000000;//TO_UNCAC(0)=0x8000000000000000
    or t3, t3, t2;
    ld.d t2, t3, 0;  // value
    st.d t2, t0, REG_DEFAULTV_OFF;  // defaultv

update_next:
    addi.d t4, t4, 1;   // i++
    addi.d t0, t0, REG_SIZE;  // 获取下一个寄存器结构体首地址
    bne t4, t5, update_loop;

update_exit:
    move ra, t7 //还原ra
    jirl zero, ra, 0;
END(__update_conf_reg)

