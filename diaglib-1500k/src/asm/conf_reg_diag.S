# --------------------------------------------------------------------------------------------------
# 文件说明:   conf_reg_diag.S
#             芯片配置寄存器遍历引擎（LoongArch64 汇编版）。
# 合同需求:   R2.1 / R2.2：芯片配置寄存器遍历引擎（与 conf_reg.h 的 44 项/104 字节布局由编译期断言绑定）
#             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
#
# 这段汇编负责两件事，二者共用同一张表 ls2k1500_conf_reg（定义在 C 文件 diag_conf_reg.c）：
#   1) __update_conf_reg：上电最开始调用，把 need_diag=1 的寄存器实测值写回表里的
#      defaultv 字段，作为后续诊断的期望值。
#   2) __conf_reg_diag：逐项读取寄存器，按 mask 取出需要比较的位，与 defaultv 比较；
#      任意一项不一致就返回 1，全部一致返回 0。
#
# 为什么用汇编实现：配置寄存器项数多、访问宽且需要绕过 C 编译器可能产生的缓存/重排，
# 用固定偏移直接访问最稳妥；同时这张表也被 C 端编译期断言检查布局，字段偏移不能改。
#
# 表项布局（每个结构体 REG_SIZE = 104 字节）：
#   +0    name[64]      名字字符串
#   +64   defaultv      期望值（__update_conf_reg 会覆盖它）
#   +72   addr          寄存器物理偏移
#   +80   mask          只比较被置 1 的位（按比较位过滤）
#   +88   need_diag     1=参与检查，0=跳过
# 寄存器物理地址通过 0x8000000000000000 或运算转换为未缓存访问地址，保证直接读硬件。
# 本函数只读寄存器，不写外设；唯一写入的是 __update_conf_reg 对表自身 defaultv 的更新。
# --------------------------------------------------------------------------------------------------
#include "diag_asm.h"
#include "regdef.h"

#define	PRINTSTR(x) \
	.section .rodata;98: .asciz x; .text; la.local a0, 98b; bl stringserial;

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
    la.local t0, ls2k1500_conf_reg;
    li.w t4, 0;
    li.w t5, 44;
    # 循环变量 t4 从 0 到 43（共 44 项），t0 指向当前表项首地址。
    # t5 是循环上限；t8 保存返回值（0=通过，1=发现不一致）。
    # for(int i = 0; i < 44; i++)
diag_loop:
    # 先看 need_diag：为 0 的项直接跳过，不访问硬件，避免误读会变化的状态位。
    ld.d t3, t0, REG_NEEDDIAG_OFF;  // need_diag
    beqz t3, diag_next //不需要诊断当前寄存器
    # t1 保存名字地址，诊断失败时方便打印定位（当前日志宏被注释，保留现场）。
    addi.d t1, t0, REG_NAME_OFF;  // NAME
    # 把物理偏移转成未缓存地址：最高位置 1 后 CPU 直接访问外设寄存器，不经过缓存。
    ld.d t3, t0, REG_ADDR_OFF;  // addr
    li.d t2, 0x8000000000000000;//TO_UNCAC(0)=0x8000000000000000
    or t3, t3, t2;
    # 读当前硬件值，并按 mask 清掉不参与比较的位。
    ld.d t2, t3, 0;  // value
    ld.d t6, t0, REG_MASK_OFF; // mask
    and t2, t2, t6;  // value &= mask
    # 期望值同样按 mask 过滤后比较，只检查约定有效的位。
    ld.d t3, t0, REG_DEFAULTV_OFF;  // defaultv
    and t3, t3, t6;  // defaultv &= mask
    # 需要比较的位完全一致则继续下一项；不一致就落到 dbg_msg 置错误返回码。
    beq t2, t3, diag_next; // if(i != 44) i++

dbg_msg:
    # 发现任意一项不一致：置返回码 1，保存名字指针到 a0，便于上层日志输出。
    # 下面几行打印语句保持注释状态，避免裸机环境依赖未接入的串口打印函数。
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
    la.local t0, ls2k1500_conf_reg;
    li.w t4, 0;
    li.w t5, 44;
    # __update_conf_reg 的循环：对 need_diag=1 的寄存器读一次当前值，
    # 直接写进表项 defaultv。这样后续比较的是“本次上电真实值”，而不是编译时写死的值，
    # 能适配不同芯片批次和引导程序配置，同时仍然能发现运行期篡改。
    # for(int i = 0; i < 44; i++)
update_loop:
    ld.d t3, t0, REG_NEEDDIAG_OFF;  // need_diag
    beqz t3, update_next //不需要诊断当前寄存器
    # 读取物理寄存器时同样转成未缓存地址，保证拿到的是硬件真实值。
    ld.d t3, t0, REG_ADDR_OFF;  // addr
    li.d t2, 0x8000000000000000;//TO_UNCAC(0)=0x8000000000000000
    or t3, t3, t2;
    ld.d t2, t3, 0;  // value
    # 只更新表内存，不写任何外设寄存器，因此可以在上电早期安全执行。
    st.d t2, t0, REG_DEFAULTV_OFF;  // defaultv

update_next:
    addi.d t4, t4, 1;   // i++
    addi.d t0, t0, REG_SIZE;  // 获取下一个寄存器结构体首地址
    bne t4, t5, update_loop;

update_exit:
    move ra, t7 //还原ra
    jirl zero, ra, 0;
END(__update_conf_reg)

