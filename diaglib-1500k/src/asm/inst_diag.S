# --------------------------------------------------------------------------------------------------
# 合同需求:   R3.1 指令集运算检测：按指令类逐项实现，每类跑真实指令并与预期常量比对
#             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
# --------------------------------------------------------------------------------------------------
#include "regdef.h"

.data
.align 4
test_var:
    .word 0x12345678, 0x9ABCDEF0, 0x12345678, 0x9ABCDEF0 //ld
    .word 0x0, 0x0, 0x0, 0x0 //st

test_fvar:
	.word 0x12345678, 0x9abcdef0
	.word 0x0, 0x0

.text
//clear test_var st
clear_test_var_st:
	la	t0, test_var;
    li.d t2, 0x0;
    st.d t2, t0, 0x10;
    st.d t2, t0, 0x18;
    addi.d t8, t8, 4;
    jirl zero, t8, 0;

.global __inst_arithmetic;
__inst_arithmetic:
// add.w
    li.w t0, 0x55555555;
    li.w t1, 0xaaaaaaaa;
    li.w t3, 0xffffffff;
    add.w t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//add.d
    li.d t0, 0x5555555555555555;
    li.d t1, 0xaaaaaaaaaaaaaaaa;
    li.d t3, 0xffffffffffffffff;
    add.d t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// sub.w
    li.w t0, 0x55555555;
    li.w t1, 0xaaaaaaaa;
    li.w t3, 0x55555555;
    sub.w t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// sub.d
    li.d t0, 0x5555555555555555;
    li.d t1, 0xaaaaaaaaaaaaaaaa;
    li.d t3, 0x5555555555555555;
    sub.d t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// addi.w
    li.w t0, 0x55555555;
    li.w t3, 0x555555ff;
    addi.w t2, t0, 0xaa;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// addi.d
    li.d t0, 0x5555555555555555;
    li.d t3, 0x5555555555555aff;
    addi.d t2, t0, 0x5aa;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// addu16i.d
    li.d t0, 0x5555555555555555;
    li.d t3, 0x555555555aff5555;
    addu16i.d t2, t0, 0x5aa;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// alsl.w
    li.w t0, 0xaa;
    li.w t1, 0x55555555;
    li.w t3, 0x55555aa5;
    alsl.w t2, t0, t1, 3;   //指令与手册描述不符，sa = 3，不是sa+1=3
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// alsl.d
    li.d t0, 0xaa;
    li.d t1, 0x5555555555555555;
    li.d t3, 0x5555555555555aa5;
    alsl.d t2, t0, t1, 3;   //指令与手册描述不符，sa = 3，不是sa+1=3
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// alsl.wu
    li.w t0, 0xaa;
    li.w t1, 0x55555555;
    li.w t3, 0x55555aa5;
    alsl.wu t2, t0, t1, 3;   //指令与手册描述不符，sa = 3，不是sa+1=3
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// lu12i.w
    li.w t3, 0x55555000;
    lu12i.w t2, 0x55555;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// lu32i.d
    li.d t2, 0xaaaaaaaaaaaaaaaa;
    li.d t3, 0x55555aaaaaaaa;
    lu32i.d t2, 0x55555;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// lu52i.d
    li.d t1, 0xaaaaaaaaaaaaaaaa;
    li.d t3, 0x555aaaaaaaaaaaaa;
    lu52i.d t2, t1, 0x555;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// slt
    li.w t0, 0x55555555;
    li.w t1, 0x5a5a5a5a;
    li.w t3, 1;
    slt t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

    li.w t3, 0;
    slt t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// sltu
    li.w t0, 0x55555555;
    li.w t1, 0xaaaaaaaa;
    li.w t3, 1;
    sltu t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

    li.w t3, 0;
    sltu t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// slti
    li.w t0, 0xaaaaaaaa;
    li.w t3, 1;
    slti t2, t0, 0x555;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// sltui
    li.w t0, 0xaaaaaaaa;
    li.w t3, 0;
    sltui t2, t0, 0x555;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//pcaddi
	pcaddi t3, 0x5aaaa;
    addi.d t3, t3, 8
	pcaddi t2, 0x5aaaa;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//pcaddu12i
	pcaddu12i t3, 0x5aaaa;
    addi.d t3, t3, 8
	pcaddu12i t2, 0x5aaaa;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//pcaddu18i
	pcaddu18i t3, 0x5aaaa;
    addi.d t3, t3, 8
	pcaddu18i t2, 0x5aaaa;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//pcalau12i
	pcaddu18i t3, 0x5aaaa;
    addi.d t3, t3, 8
	pcaddu18i t2, 0x5aaaa;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//and
	li.d t0, 0x5555555555555555;
	li.d t1, 0xaaaaaaaaaaaaaaaa;
	li.d t3, 0x0;
	and t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//or
	li.d t0, 0x5555555555555555;
	li.d t1, 0xaaaaaaaaaaaaaaaa;
	li.d t3, 0xffffffffffffffff;
	or t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//nor
	li.d t0, 0x5555555555555555;
	li.d t1, 0xaaaaaaaaaaaaaaaa;
	li.d t3, 0x0;
	nor t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//and、or、xor组合
	li.d t0, 0x5555555555555555;
	li.d t1, 0xaaaaaaaaaaaaaaaa;
	and t2, t0, t1;
	li.d t0, 0x5555555555555555;
	or t2, t2, t0;
    nor t2, t2, t2;
	li.d t3, 0xaaaaaaaaaaaaaaaa;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//xor
	li.d t0, 0x5555555555555555;
	li.d t1, 0xaaaaaaaaaaaaaaaa;
	li.d t3, 0xffffffffffffffff;
	xor t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//andn
	li.d t0, 0x5555555555555555;
	li.d t1, 0xaaaaaaaaaaaaaaaa;
	li.d t3, 0x5555555555555555;
	andn t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//orn
	li.d t0, 0xaaaaaaaaaaaaaaaa;
	li.d t1, 0xaaaaaaaaaaaaaaaa;
	li.d t3, 0xffffffffffffffff;
	orn t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//andi
	li.d t0, 0x5555555555555555;
	li.d t3, 0x0;
	andi t2, t0, 0xaa;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//ori
	li.d t0, 0x5555555555555555;
	li.d t3, 0x55555555555555ff;
	ori t2, t0, 0xaa;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//xori
	li.d t0, 0x5555555555555555;
	li.d t3, 0x55555555555555ff;
	xori t2, t0, 0xaa;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//nop
	nop

//mul.w
	li.w t0, 0x55555555;
	li.w t1, 0xaaaaaaaa;
	li.w t3, 0x71C71C72;
	mul.w t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//mulh.w
	li.w t0, 0x55555555;
	li.w t1, 0xaaaaaaaa;
	li.d t3, 0xffffffffe38e38e3;
	mulh.w t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//mulh.wu
	li.w t0, 0x55555555;
	li.w t1, 0xaaaaaaaa;
	li.w t3, 0x38e38e38;
	mulh.wu t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//mul.d
	li.d t0, 0x5555555555555555;
	li.d t1, 0xaaaaaaaaaaaaaaaa;
	li.d t3, 0x1c71c71c71c71c72;
	mul.d t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//mulh.d
	li.d t0, 0x5555555555555555;
	li.d t1, 0xaaaaaaaaaaaaaaaa;
	li.d t3, 0xe38e38e38e38e38e;
	mulh.d t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//mulh.du
	li.d t0, 0x5555555555555555;
	li.d t1, 0xaaaaaaaaaaaaaaaa;
	li.d t3, 0x38e38e38e38e38e3;
	mulh.du t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//mulw.d.w
	li.w t0, 0x55555555;
	li.w t1, 0xaaaaaaaa;
	li.d t3, 0xe38e38e371c71c72;
	mulw.d.w t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//mulw.d.wu
	li.w t0, 0x55555555;
	li.w t1, 0xaaaaaaaa;
	li.d t3, 0x38E38E3871C71C72;
	mulw.d.wu t2, t0, t1;
1:
	la a0, 1b;
	bne t2, t3, erro_exit;

//div.w
    li.w t0, 0x20000000;
    li.w t1, 0x10000000;
    li.d t3, 0x2;
    div.w t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//mod.w
    li.w t0, 0x2000000f;
    li.w t1, 0x10000000;
    li.w t3, 0xf;
    mod.w t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//div.wu
    li.w t0, 0xaaaaaaaa;
    li.w t1, 0x55555555;
    li.w t3, 0x2;
    div.wu t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//mod.wu
    li.w t0, 0xaaaaaaaf;
    li.w t1, 0x55555555;
    li.w t3, 0x5;
    mod.wu t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//div.d
    li.d t0, 0x2000000000000000;
    li.d t1, 0x1000000000000000;
    li.d t3, 0x2;
    div.d t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//mod.d
    li.d t0, 0x200000000000000f;
    li.d t1, 0x1000000000000000;
    li.d t3, 0xf;
    mod.d t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//div.du
    li.d t0, 0xaaaaaaaaaaaaaaaa;
    li.d t1, 0x5555555555555555;
    li.d t3, 0x2;
    div.du t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//mod.du
    li.d t0, 0xaaaaaaaaaaaaaaaf;
    li.d t1, 0x5555555555555555;
    li.d t3, 0x5;
    mod.du t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// arithmetic诊断成功
    b success_exit;

.global __inst_shift;
__inst_shift:
// sll.w
    li.w t0, 0x5555;
    li.w t1, 8;
    li.w t3, 0x555500;
    sll.w t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// srl.w
    li.w t0, 0x55550000;
    li.w t1, 8;
    li.w t3, 0x555500;
    srl.w t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// sra.w
    li.w t0, 0xaaaa0000;
    li.w t1, 8;
    li.w t3, 0xffaaaa00;
    sra.w t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// rotr.w
    li.w t0, 0x5a5a5a5a;
    li.w t1, 4;
    li.w t3, 0xa5a5a5a5;
    rotr.w t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// slli.w
    li.w t0, 0x5555;
    li.w t3, 0x555500;
    slli.w t2, t0, 8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// srli.w
    li.w t0, 0x55550000;
    li.w t3, 0x555500;
    srli.w t2, t0, 8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// srai.w
    li.w t0, 0xaaaa0000;
    li.w t3, 0xffaaaa00;
    srai.w t2, t0, 8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// rotri.w
    li.w t0, 0x5a5a5a5a;
    li.w t3, 0xa5a5a5a5;
    rotri.w t2, t0, 4;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// sll.d
    li.d t0, 0x5555;
    li.d t1, 8;
    li.d t3, 0x555500;
    sll.d t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// srl.d
    li.d t0, 0x55550000;
    li.d t1, 8;
    li.d t3, 0x555500;
    srl.d t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// sra.d
    li.d t0, 0xaaaa0000;
    li.d t1, 8;
    li.d t3, 0xaaaa00;
    sra.d t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// rotr.d
    li.d t0, 0x5a5a5a5a;
    li.d t1, 4;
    li.d t3, 0xa000000005a5a5a5;
    rotr.d t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// slli.d
    li.d t0, 0x5555;
    li.d t3, 0x555500;
    slli.d t2, t0, 8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// srli.d
    li.d t0, 0x55550000;
    li.d t3, 0x555500;
    srli.d t2, t0, 8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// srai.d
    li.d t0, 0xaaaaaaaaaaaa0000;
    li.d t3, 0xffaaaaaaaaaaaa00;
    srai.d t2, t0, 8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// rotri.d
    li.d t0, 0x5a5a5a5a;
    li.d t3, 0xa000000005a5a5a5;
    rotri.d t2, t0, 4;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// inst_shift sucecess
    b success_exit;

.global __inst_bitwise;
__inst_bitwise:
    //ext.w.b
    li.w t0, 0xaaaa5555;
    li.w t3, 0x55;
    ext.w.b t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ext.w.h
    li.w t0, 0xaaaa5555;
    li.w t3, 0x5555;
    ext.w.h t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//clo.w
    li.w t0, 0xfaaaaaaa;
    li.w t3, 0x5;
    clo.w t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//clz.w
    li.w t0, 0x05aaaaaa;
    li.w t3, 0x5;
    clz.w t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//cto.w
    li.w t0, 0x5555555f;
    li.w t3, 0x5;
    cto.w t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ctz.w
    li.w t0, 0xaaaaaaa0;
    li.w t3, 0x5;
    ctz.w t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//clo.d
    li.d t0, 0xfaaaaaaaaaaaaaaa;
    li.d t3, 0x5;
    clo.d t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//clz.d
    li.d t0, 0x05aaaaaaaaaaaaaa;
    li.d t3, 0x5;
    clz.d t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//cto.d
    li.d t0, 0x555555555555555f;
    li.d t3, 0x5;
    cto.d t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ctz.d
    li.d t0, 0xaaaaaaaaaaaaaaa0;
    li.d t3, 0x5;
    ctz.d t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//bytepick.w
	li.w t0, 0xabcdef01
    li.w t1, 0x12345678;
    li.w t3, 0x5678abcd;
    bytepick.w t2, t0, t1, 2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//bytepick.d
    li.d t0, 0x1234567890abcdef;
	li.d t1, 0x1234567890abcdef;
    li.d t3, 0x567890abcdef1234;
    bytepick.d t2, t0, t1, 2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//revb.2h
    li.w t0, 0x12345678;
    li.w t3, 0x34127856;
    revb.2h t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//revb.4h
    li.d t0, 0x1234567890abcdef;
    li.d t3, 0x34127856ab90efcd;
    revb.4h t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//revb.2w
    li.d t0, 0x1234567890abcdef;
    li.d t3, 0x78563412efcdab90;
    revb.2w t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//revb.d
    li.d t0, 0x1234567890abcdef;
    li.d t3, 0xefcdab9078563412;
    revb.d t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//revh.2w
    li.d t0, 0x1234567890abcdef;
    li.d t3, 0x56781234cdef90ab;
    revh.2w t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//revh.d
    li.d t0, 0x1234567890abcdef;
    li.d t3, 0xcdef90ab56781234;
    revh.d t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//bitrev.4b
    li.w t0, 0x12345678;
    li.w t3, 0x482c6a1e;
    bitrev.4b t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//bitrev.8b
    li.d t0, 0x1234567812345678;
    li.d t3, 0x482c6a1e482c6a1e;
    bitrev.8b t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//bitrev.w
    li.w t0, 0x12345678;
    li.w t3, 0x1e6a2c48;
    bitrev.w t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//bitrev.d
    li.d t0, 0x1234567812345678;
    li.d t3, 0x1e6a2c481e6a2c48;
    bitrev.d t2, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//bstrins.w
    li.w t0, 0xabcdef90;
    li.w t2, 0x12345678;
    li.w t3, 0x12905678;
    bstrins.w t2, t0, 23, 16;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//bstrins.d
    li.d t0, 0x1234567890abcdef;
    li.d t2, 0x1234567890abcdef;
    li.d t3, 0x1234567890efcdef;
    bstrins.d t2, t0, 23, 16;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//maskeqz
    li.d t0, 0x1234567890abcdef;
    li.d t1, 0x1;
    li.d t3, 0x1234567890abcdef;
    maskeqz t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//masknez
    li.d t0, 0x1234567890abcdef;
    li.d t1, 0x1;
    li.d t3, 0x0;
    masknez t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// inst_bitwise sucecess
    b success_exit;

.global __inst_branch;
__inst_branch:
//beq
beq:
    li.w t0, 1;
    li.w t1, 1;
    beq t0, t1, bne;

//bne
bne:
    li.w t0, 1;
    li.w t1, 0;
    bne t0, t1, blt;

// blt
blt:
    li.w t0, 0;
    li.w t1, 1;
    blt t0, t1, bge;

// bge
bge:
    li.w t0, 1;
    li.w t1, 0;
    bge t0, t1, bltu;

// bltu
bltu:
    li.w t0, 0;
    li.w t1, 1;
    bltu t0, t1, bgeu;

// bgeu
bgeu:
    li.w t0, 1;
    li.w t1, 0;
    bgeu t0, t1, beqz;

// beqz
beqz:
    li.w t0, 0;
    beqz t0, bnez;

// bnez
bnez:
    li.w t0, 1;
    bnez t0, b;

// b
b:
    b bl;

// bl
bl:
    addi.d t7, ra, 0;   // bl指令会改变ra寄存器的值，所以先备份ra寄存器t7
    bl jirl;

// jirl
jirl:
    addi.d ra, t7, 0;   // 从t7寄存器恢复ra寄存器的值
    la t0, success_exit;
    jirl zero, t0, 0;


.global __inst_normal_mem_access;
__inst_normal_mem_access:
//ld.b
	la	t0, test_var;
    li.w t3, 0x56;
    ld.b t2, t0, 1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ld.h
	la	t0, test_var;
    li.w t3, 0x1234;
    ld.h t2, t0, 2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ld.w
	la	t0, test_var;
    li.w t3, 0x9abcdef0;
    ld.w t2, t0, 4;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ld.d
	la	t0, test_var;
    li.d t3, 0x9abcdef012345678;
    ld.d t2, t0, 8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ld.bu
	la	t0, test_var;
    li.w t3, 0x56;
    ld.bu t2, t0, 1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ld.hu
	la	t0, test_var;
    li.w t3, 0x1234;
    ld.hu t2, t0, 2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ld.wu
	la	t0, test_var;
    li.d t3, 0x9abcdef0;
    ld.wu t2, t0, 4;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//st.b
	la	t0, test_var;
    li.w t2, 0x12;
    st.b t2, t0, 0x10;
	ld.b t3, t0, 0x10;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//st.h
	la	t0, test_var;
    li.w t2, 0x1234;
    st.h t2, t0, 0x10;
	ld.h t3, t0, 0x10;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//st.w
	la	t0, test_var;
    li.w t2, 0x12345678;
    st.w t2, t0, 0x10;
	ld.w t3, t0, 0x10;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//st.d
	la	t0, test_var;
    li.d t2, 0x123456789abcdef0;
    st.d t2, t0, 0x10;
	ld.d t3, t0, 0x10;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ldx.b
	la	t0, test_var;
	li.w t1, 1;
    li.w t3, 0x56;
    ldx.b t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ldx.h
	la	t0, test_var;
	li.w t1, 2;
    li.w t3, 0x1234;
    ldx.h t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ldx.w
	la	t0, test_var;
	li.w t1, 4;
    li.w t3, 0x9abcdef0;
    ldx.w t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ldx.d
	la	t0, test_var;
	li.w t1, 8;
    li.d t3, 0x9abcdef012345678;
    ldx.d t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ldx.bu
	la	t0, test_var;
	li.w t1, 1;
    li.w t3, 0x56;
    ldx.bu t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ldx.hu
	la	t0, test_var;
	li.w t1, 2;
    li.w t3, 0x1234;
    ldx.hu t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ldx.wu
	la	t0, test_var;
	li.w t1, 4;
    li.d t3, 0x9abcdef0;
    ldx.wu t2, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//stx.b
	la	t0, test_var;
	li.w t1, 0x10;
    li.w t2, 0x12;
    stx.b t2, t0, t1;
	ldx.b t3, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//stx.h
	la	t0, test_var;
	li.w t1, 0x10;
    li.w t2, 0x1234;
    stx.h t2, t0, t1;
	ldx.h t3, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//stx.w
	la	t0, test_var;
	li.w t1, 0x10;
    li.w t2, 0x12345678;
    stx.w t2, t0, t1;
	ldx.w t3, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//stx.d
	la	t0, test_var;
	li.w t1, 0x10;
    li.d t2, 0x123456789abcdef0;
    stx.d t2, t0, t1;
	ldx.d t3, t0, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//clear test_var st
    la t8, 1f;
1:
    b clear_test_var_st;

//ldptr.w
	la	t0, test_var;
    li.w t3, 0x9abcdef0;
	ldptr.w t2, t0, 4;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ldptr.d
	la	t0, test_var;
    li.d t3, 0x9abcdef012345678;
	ldptr.d t2, t0, 8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//preld
// TODO:


//preldx
// TODO:

//stptr.w
	la	t0, test_var;
    li.w t2, 0x12345678;
    stptr.w t2, t0, 0x10;
	ldptr.w t3, t0, 0x10;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//stptr.d
	la	t0, test_var;
    li.d t2, 0x123456789abcdef0;
    stptr.d t2, t0, 0x10;
	ldptr.d t3, t0, 0x10;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// __inst_normal_mem_access sucecess
    b success_exit;


.global __inst_bounds_check_mem_access;
__inst_bounds_check_mem_access:
// ldgt.b
    la t0, test_var;
    addi.d t1, t0, 1;
    addi.d t4, t0, 0;
    li.w t3, 0x56;
    ldgt.b t2, t1, t4;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ldgt.h
    la t0, test_var;
    addi.d t1, t0, 2;
    addi.d t4, t0, 0;
    li.w t3, 0x1234;
    ldgt.h t2, t1, t4;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ldgt.w
    la t0, test_var;
    addi.d t1, t0, 4;
    addi.d t4, t0, 0;
    li.w t3, 0x9abcdef0;
    ldgt.w t2, t1, t4;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ldgt.d
    la t0, test_var;
    addi.d t1, t0, 8;
    addi.d t4, t0, 0;
    li.d t3, 0x9abcdef012345678;
    ldgt.d t2, t1, t4;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ldle.b
    la t0, test_var;
    addi.d t1, t0, 1;
    addi.d t4, t0, 0;
    li.w t3, 0x78;
    ldle.b t2, t4, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ldle.h
    la t0, test_var;
    addi.d t1, t0, 2;
    addi.d t4, t0, 0;
    li.w t3, 0x5678;
    ldle.h t2, t4, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ldle.w
    la t0, test_var;
    addi.d t1, t0, 4;
    addi.d t4, t0, 0;
    li.w t3, 0x12345678;
    ldle.w t2, t4, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ldle.d
    la t0, test_var;
    addi.d t1, t0, 8;
    addi.d t4, t0, 0;
    li.d t3, 0x9abcdef012345678;
    ldle.d t2, t4, t1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//clear test_var st
    la t8, 1f;
1:
    b clear_test_var_st;

// stgt.b
    la t0, test_var;
    addi.d t1, t0, 0x11;
    addi.d t4, t0, 0x10;
    li.d t3, 0x78;
    stgt.b t3, t1, t4;
    ld.b t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// stgt.h
    la t0, test_var;
    addi.d t1, t0, 0x12;
    addi.d t4, t0, 0x10;
    li.d t3, 0x5678;
    stgt.h t3, t1, t4;
    ld.h t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// stgt.w
    la t0, test_var;
    addi.d t1, t0, 0x14;
    addi.d t4, t0, 0x10;
    li.d t3, 0x12345678;
    stgt.w t3, t1, t4;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// stgt.d
    la t0, test_var;
    addi.d t1, t0, 0x18;
    addi.d t4, t0, 0x10;
    li.d t3, 0x123456789abcdef0;
    stgt.d t3, t1, t4;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//clear test_var st
    la t8, 1f;
1:
    b clear_test_var_st;

// stle.b
    la t0, test_var;
    addi.d t1, t0, 0x11;
    addi.d t4, t0, 0x10;
    li.d t3, 0x78;
    stle.b t3, t4, t1;
    ld.b t2, t4, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// stle.h
    la t0, test_var;
    addi.d t1, t0, 0x12;
    addi.d t4, t0, 0x10;
    li.d t3, 0x5678;
    stle.h t3, t4, t1;
    ld.h t2, t4, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// stle.w
    la t0, test_var;
    addi.d t1, t0, 0x14;
    addi.d t4, t0, 0x10;
    li.d t3, 0x12345678;
    stle.w t3, t4, t1;
    ld.w t2, t4, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// stle.d
    la t0, test_var;
    addi.d t1, t0, 0x18;
    addi.d t4, t0, 0x10;
    li.d t3, 0x123456789abcdef0;
    stle.d t3, t4, t1;
    ld.d t2, t4, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// __inst_bounds_check_mem_access sucecess
    b success_exit;

.global __inst_atomic_mem_access;
__inst_atomic_mem_access:
    la t8, 1f;
1:
    b clear_test_var_st;

// amswap.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t3, 0x12345678;
    amswap.w t2, t3, t1;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amswap.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t3, 0x123456789abcdef0;
    amswap.d t2, t3, t1;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amswap_db.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t3, 0x12345678;
    amswap_db.w t2, t3, t1;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amswap_db.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t3, 0x123456789abcdef0;
    amswap_db.d t2, t3, t1;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amadd.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t3, 1;
    amadd.w t2, t3, t1;
    add.w t3, t2, t3;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amadd.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t3, 1;
    amadd.d t2, t3, t1;
    add.d t3, t2, t3;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amadd_db.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t3, 1;
    amadd_db.w t2, t3, t1;
    add.w t3, t2, t3;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amadd_db.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t3, 1;
    amadd_db.d t2, t3, t1;
    add.d t3, t2, t3;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amand.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t3, 0x55555555;
    amand.w t2, t3, t1;
    and t3, t2, t3;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amand.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t3, 0x5555555555555555;
    amand.d t2, t3, t1;
    and t3, t2, t3;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amand_db.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t3, 0x55555555;
    amand_db.w t2, t3, t1;
    and t3, t2, t3;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amand_db.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t3, 0x5555555555555555;
    amand_db.d t2, t3, t1;
    and t3, t2, t3;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amor.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t3, 0x55555555;
    amor.w t2, t3, t1;
    or t3, t2, t3;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amor.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t3, 0x5555555555555555;
    amor.d t2, t3, t1;
    or t3, t2, t3;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amor_db.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t3, 0x55555555;
    amor_db.w t2, t3, t1;
    or t3, t2, t3;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amor_db.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t3, 0x5555555555555555;
    amor_db.d t2, t3, t1;
    or t3, t2, t3;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amxor.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t3, 0x55555555;
    amxor.w t2, t3, t1;
    xor t3, t2, t3;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amxor.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t3, 0x5555555555555555;
    amxor.d t2, t3, t1;
    xor t3, t2, t3;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amxor_db.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t3, 0x55555555;
    amxor_db.w t2, t3, t1;
    xor t3, t2, t3;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// amxor_db.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t3, 0x5555555555555555;
    amxor_db.d t2, t3, t1;
    xor t3, t2, t3;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammax.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t2, 0x5a5a5a5a;
    li.w t3, 0x55555555;
    st.w t3, t1, 0;
    ammax.w t2, t3, t1;
    ld.w t3, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammax.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t2, 0x5a5a5a5a5a5a5a5a;
    li.d t3, 0x5555555555555555;
    st.d t3, t1, 0;
    ammax.d t2, t3, t1;
    ld.d t3, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammax_db.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t2, 0x5a5a5a5a;
    li.w t3, 0x55555555;
    st.w t3, t1, 0;
    ammax_db.w t2, t3, t1;
    ld.w t3, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammax_db.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t2, 0x5a5a5a5a5a5a5a5a;
    li.d t3, 0x5555555555555555;
    st.d t3, t1, 0;
    ammax_db.d t2, t3, t1;
    ld.d t3, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammin.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t2, 0x5a5a5a5a;
    li.w t3, 0x55555555;
    st.w t2, t1, 0;
    ammin.w t2, t3, t1;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammin.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t2, 0x5a5a5a5a5a5a5a5a;
    li.d t3, 0x5555555555555555;
    st.d t2, t1, 0;
    ammin.d t2, t3, t1;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammin_db.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t2, 0x5a5a5a5a;
    li.w t3, 0x55555555;
    st.w t2, t1, 0;
    ammin_db.w t2, t3, t1;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammin_db.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t2, 0x5a5a5a5a5a5a5a5a;
    li.d t3, 0x5555555555555555;
    st.d t2, t1, 0;
    ammin_db.d t2, t3, t1;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammax.wu
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t2, 0x5a5a5a5a;
    li.w t3, 0x55555555;
    st.w t3, t1, 0;
    ammax.wu t2, t3, t1;
    ld.w t3, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammax.du
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t2, 0x5a5a5a5a5a5a5a5a;
    li.d t3, 0x5555555555555555;
    st.d t3, t1, 0;
    ammax.du t2, t3, t1;
    ld.d t3, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammax_db.wu
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t2, 0x5a5a5a5a;
    li.w t3, 0x55555555;
    st.w t3, t1, 0;
    ammax_db.wu t2, t3, t1;
    ld.w t3, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammax_db.du
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t2, 0x5a5a5a5a5a5a5a5a;
    li.d t3, 0x5555555555555555;
    st.d t3, t1, 0;
    ammax_db.du t2, t3, t1;
    ld.d t3, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammin.wu
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t2, 0x5a5a5a5a;
    li.w t3, 0x55555555;
    st.w t2, t1, 0;
    ammin.wu t2, t3, t1;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammin.du
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t2, 0x5a5a5a5a5a5a5a5a;
    li.d t3, 0x5555555555555555;
    st.d t2, t1, 0;
    ammin.du t2, t3, t1;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammin_db.wu
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t2, 0x5a5a5a5a;
    li.w t3, 0x55555555;
    st.w t2, t1, 0;
    ammin_db.wu t2, t3, t1;
    ld.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ammin_db.du
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t2, 0x5a5a5a5a5a5a5a5a;
    li.d t3, 0x5555555555555555;
    st.d t2, t1, 0;
    ammin_db.du t2, t3, t1;
    ld.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ll.w
    la t0, test_var;
    ll.w t2, t0, 0;
    li.w t3, 0x12345678;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// ll.d
    la t0, test_var;
    ll.d t2, t0, 0;
    li.d t3, 0x9abcdef012345678;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// sc.w
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.w t2, 0x55555555;
    li.w t3, 1;
    sc.w t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// sc.d
    la t0, test_var;
    addi.d t1, t0, 0x10;
    li.d t2, 0xaaaaaaaaaaaaaaaa;
    li.d t3, 1;
    sc.d t2, t1, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// __inst_atomic_mem_access sucecess
    b success_exit;


.global __inst_crc_check
__inst_crc_check:
//crc.w.b.w
	li.w t0, 0x12345678;
	li.w t1, 0x12;
	li.w t3, 0xad75bc10;
	crc.w.b.w t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//crc.w.h.w
	li.w t0, 0x12345678;
	li.w t1, 0x1234;
	li.w t3, 0x2d7d97b4;
	crc.w.h.w t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//crc.w.w.w
	li.w t0, 0x12345678;
	li.d t1, 0x9abcedf0;
	li.w t3, 0xf1df9674;
	crc.w.w.w t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//crc.w.d.w
	li.w t0, 0x12345678;
	li.d t1, 0x123456789abcedf0;
	li.w t3, 0x5ff0b01d;
	crc.w.d.w t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//crcc.w.b.w
	li.w t0, 0x12345678;
	li.w t1, 0x12;
	li.w t3, 0xa368f0c;
	crcc.w.b.w t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//crcc.w.h.w
	li.w t0, 0x12345678;
	li.w t1, 0x1234;
	li.w t3, 0xaa68fcf7;
	crcc.w.h.w t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//crcc.w.w.w
	li.w t0, 0x12345678;
	li.d t1, 0x9abcedf0;
	li.w t3, 0x2a2ff44;
	crcc.w.w.w t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//crcc.w.d.w
	li.w t0, 0x12345678;
	li.d t1, 0x123456789abcedf0;
	li.w t3, 0xf9c34a6a;
	crcc.w.d.w t2, t1, t0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// __inst_crc_check sucecess
    b success_exit;

.global __inst_misc
__inst_misc:

//rdtimel.w
	rdtimel.w t2, t0;

	li.w t4, 0x10;
	li.w t5, 1
2:
	sub.w t4, t4, t5;
	bnez t4, 2b;

	rdtimel.w t3, t1;
1:
    la a0, 1b;
    bne t0, t1, erro_exit;
    beq t2, t3, erro_exit;

//rdtimeh.w
	rdtimeh.w t2, t0;
	rdtimeh.w t3, t1;
1:
    la a0, 1b;
    bne t0, t1, erro_exit;

//rdtime.d
	rdtime.d t2, t0;

	li.w t4, 0x10;
	li.w t5, 1
2:
	sub.w t4, t4, t5;
	bnez t4, 2b;

	rdtime.d t3, t1;
1:
    la a0, 1b;
    bne t0, t1, erro_exit;
    beq t2, t3, erro_exit;

//cpucfg
	li.w t0, 0;
	li.w t3, 0x14a000;
	cpucfg t2, t0;
    bne t2, t3, erro_exit;

// __inst_misc sucecess
    b success_exit;


.global __inst_float_arithmetic;
__inst_float_arithmetic:
//fadd.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402d70a4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0x40bb3334;    // float 5.85 = 3.14 + 2.71

    fadd.s ft2, ft0, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fadd.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0x4017666666666666;    // double 5.85 = 3.14 + 2.71

    fadd.d ft2, ft0, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fsub.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402d70a4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0x3EDC28F8;    // float 0.43 = 3.14 - 2.71

    fsub.s ft2, ft0, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fsub.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0x3FDB851EB851EB88;    // double 0.43 = 3.14 - 2.71

    fsub.d ft2, ft0, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmul.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402d70a4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0x41082681;    // float 8.5094 = 3.14 * 2.71

    fmul.s ft2, ft0, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmul.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0x402104D013A92A30;    // double 8.5094 = 3.14 * 2.71

    fmul.d ft2, ft0, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fdiv.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402d70a4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0x3F944F5A;    // float 1.158671587 = 3.14 /2.71

    fdiv.s ft2, ft0, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fdiv.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0x3ff289eb37bbfc39;    // double 1.158671587 = 3.14 / 2.71

    fdiv.d ft2, ft0, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmadd.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402d70a4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0x413382aa;    // float 11.2194 = 3.14 * 2.71 + 3.14

    fmadd.s ft2, ft0, ft1, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmadd.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0x4026705532617C1C;    // double 11.2194 = 3.14 * 2.71 + 3.14

    fmadd.d ft2, ft0, ft1, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmsub.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402d70a4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0x40b994b0;    // float 5.7994 = 3.14 * 2.71 - 2.71

    fmsub.s ft2, ft0, ft1, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmsub.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0x40173295E9E1B08A;    // double 5.7994 = 3.14 * 2.71 - 2.71

    fmsub.d ft2, ft0, ft1, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fnmadd.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402d70a4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0xC13382AA;    // float -11.2194 = -(3.14 * 2.71 + 3.14)

    fnmadd.s ft2, ft0, ft1, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fnmadd.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0xC026705532617C1C;    // double -11.2194 = (3.14 * 2.71 + 3.14)

    fnmadd.d ft2, ft0, ft1, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fnmsub.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402d70a4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0xC0B994B0;    // float -5.7994 = -(3.14 * 2.71 - 2.71)

    fnmsub.s ft2, ft0, ft1, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fnmsub.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0xC0173295E9E1B08A;    // double -5.7994 = (3.14 * 2.71 - 2.71)

    fnmsub.d ft2, ft0, ft1, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmax.s
    li.w t3, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft3, t3;
    li.w t1, 0x402d70a4;    // float 2.71
    movgr2fr.w ft1, t1;

    fmax.s ft2, ft3, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmax.d
    li.d t3, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft3, t3;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;

    fmax.d ft2, ft3, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmin.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t3, 0x402d70a4;    // float 2.71
    movgr2fr.w ft3, t3;

    fmin.s ft2, ft3, ft0;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmin.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t3, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft3, t3;

    fmin.d ft2, ft3, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmaxa.s
    li.w t3, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft3, t3;
    li.w t1, 0x402d70a4;    // float 2.71
    movgr2fr.w ft1, t1;

    fmaxa.s ft2, ft3, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmaxa.d
    li.d t3, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft3, t3;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;

    fmaxa.d ft2, ft3, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmina.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t3, 0x402d70a4;    // float 2.71
    movgr2fr.w ft3, t3;

    fmina.s ft2, ft3, ft0;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fmina.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t3, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft3, t3;

    fmina.d ft2, ft3, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fabs.s
    li.w t3, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft3, t3;
    li.w t0, 0xC048F5C3;    // float -3.14
    movgr2fr.w ft0, t0;

    fabs.s ft2, ft0;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fabs.d
    li.d t3, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft3, t3;
    li.d t0, 0xC0091EB851EB851F;    // double -3.14
    movgr2fr.d ft0, t0;

    fabs.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fneg.s
    li.w t3, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft3, t3;
    li.w t0, 0xC048F5C3;    // float -3.14
    movgr2fr.w ft0, t0;

    fneg.s ft2, ft0;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fneg.d
    li.d t3, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft3, t3;
    li.d t0, 0xC0091EB851EB851F;    // double -3.14
    movgr2fr.d ft0, t0;

    fneg.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fsqrt.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t3, 0x3FE2D10B;    // float 3.14 = 1.772004515 * 1.772004515
    movgr2fr.w ft3, t3;

    fsqrt.s ft2, ft0;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fsqrt.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t3, 0x3ffc5a2167edbdcd;    // double 3.14 = 1.772004514666935 * 1.772004514666935;
    movgr2fr.d ft3, t3;

    fsqrt.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//frecip.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t3, 0x3ea30eac;    // float 0.3184713125228882 = 1.0 * 3.14
    movgr2fr.w ft3, t3;

    frecip.s ft2, ft0;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//frecip.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t3, 0x3fd461d59ae78a99;    // double 0.3184713375796178 = 1.0 * 3.14;
    movgr2fr.d ft3, t3;

    frecip.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//frsqrt.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t3, 0x3F10781B;    // float 0.564332648 = 1.0 * sqrt(3.14)
    movgr2fr.w ft3, t3;

    frsqrt.s ft2, ft0;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//frsqrt.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t3, 0x3fe20f035764e140;    // double 0.5643326479831003 = 1.0 * sqrt(3.14);
    movgr2fr.d ft3, t3;

    frsqrt.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;


//fscaleb.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x4;			// float = int = 4
    movgr2fr.w ft1, t1;
    li.w t3, 0x4248F5C3;    // float 50.24

    fscaleb.s ft2, ft0, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fscaleb.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4;					// double = int = 4
    movgr2fr.d ft1, t1;
    li.d t3, 0x40491EB851EB851F;    // double 50.24

    fscaleb.d ft2, ft0, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//flogb.s
	li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t3, 0x3f800000;    // float 1

    flogb.s ft2, ft0;	//计算结果取整
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//flogb.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t3, 0x3ff0000000000000;    //double 1

    flogb.d ft2, ft0;	//计算结果取整
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fcopysign.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0xC02D70A4;	// float -2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0xC048F5C3;    // float -3.14

    fcopysign.s ft2, ft0, ft1;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fcopysign.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0xC005AE147AE147AE;	// double -2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0xC0091EB851EB851F;    // double -3.14

    fcopysign.d ft2, ft0, ft1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fclass.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t3, 0x80;    // positive value normal

    fclass.s ft2, ft0;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// 备份fcc0寄存器的值到t7，浮点比较指令诊断完后还原
    movcf2gr t7, $fcc0;

// fcmp.caf.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.caf.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cun.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.cun.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.ceq.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.ceq.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cueq.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.cueq.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.clt.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.clt.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cult.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.cult.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cne.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 1;

    fcmp.cne.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cor.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 1;

    fcmp.cor.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cune.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 1;

    fcmp.cune.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.saf.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.saf.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sun.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.sun.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.seq.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.seq.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sueq.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.sueq.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.slt.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.slt.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sult.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.sult.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sle.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.sle.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sule.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 0;

    fcmp.sule.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sne.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 1;

    fcmp.sne.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sor.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 1;

    fcmp.sor.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sune.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x402D70A4;    // float 2.71
    movgr2fr.w ft1, t1;
    li.w t3, 1;

    fcmp.sune.s $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.caf.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.caf.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cun.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.cun.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.ceq.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.ceq.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cueq.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.cueq.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.clt.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.clt.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cult.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.cult.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cne.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 1;

    fcmp.cne.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cor.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 1;

    fcmp.cor.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.cune.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 1;

    fcmp.cune.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.saf.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.saf.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sun.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.sun.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.seq.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.seq.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sueq.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.sueq.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.slt.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.slt.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sult.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.sult.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sle.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.sle.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sule.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 0;

    fcmp.sule.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sne.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 1;

    fcmp.sne.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sor.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 1;

    fcmp.sor.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fcmp.sune.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x4005AE147AE147AE;    // double 2.71
    movgr2fr.d ft1, t1;
    li.d t3, 1;

    fcmp.sune.d $fcc0, ft0, ft1;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// 浮点比较诊断结束，从t7还原fcc0
    movgr2cf $fcc0, t7;

//fcvt.s.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t3, 0x4048f5c3;    // float 3.14

    fcvt.s.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fcvt.d.s
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.d t3, 0x40091eb860000000;    // double 3.14

    fcvt.d.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ffint.s.w
    li.d t0, 0x34fb5e3;    // int 55555555
    movgr2fr.d ft0, t0;
    li.d t3, 0x4C53ED79;    // float 55555555

    ffint.s.w ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ffint.s.l
    li.d t0, 0x13BCBF936B38E3;    // int 5555555555555555
    movgr2fr.d ft0, t0;
    li.d t3, 0x599DE5FD;    // double 5555555555555555

    ffint.s.l ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ffint.d.w
    li.d t0, 0x34fb5e3;    // int 55555555
    movgr2fr.d ft0, t0;
    li.d t3, 0x418A7DAF18000000;    // float 55555555

    ffint.d.w ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ffint.d.l
    li.d t0, 0x13BCBF936B38E3;    // int 5555555555555555
    movgr2fr.d ft0, t0;
    li.d t3, 0x4333BCBF936B38E3;    // double 5555555555555555

    ffint.d.l ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftint.w.s
    li.d t0, 0x45AD9C72;    // float 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b4;    // int 5556

    ftint.w.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftint.w.d
    li.d t0, 0x40B5B38E353F7CEE;    // double 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b4;    // int 5556

    ftint.w.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftint.l.s
    li.d t0, 0x45AD9C72;    // float 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b4;    // int 5556

    ftint.l.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftint.l.d
    li.d t0, 0x4225555555553917;    // double 45812984490.6115
    movgr2fr.d ft0, t0;
    li.d t3, 0xaaaaaaaab;    // int 45812984491

    ftint.l.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrm.w.s
    li.d t0, 0x45AD9C72;    // float 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b3;    // int 5555

    ftintrm.w.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrm.w.d
    li.d t0, 0x40B5B38E353F7CEE;    // double 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b3;    // int 5555

    ftintrm.w.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrm.l.s
    li.d t0, 0x45AD9C72;    // float 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b3;    // int 5555

    ftintrm.l.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrm.l.d
    li.d t0, 0x4225555555553917;    // double 45812984490.6115
    movgr2fr.d ft0, t0;
    li.d t3, 0xaaaaaaaaa;    // int 45812984490

    ftintrm.l.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrp.w.s
    li.d t0, 0x45AD9C72;    // float 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b4;    // int 5556

    ftintrp.w.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrp.w.d
    li.d t0, 0x40B5B38E353F7CEE;    // double 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b4;    // int 5556

    ftintrp.w.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrp.l.s
    li.d t0, 0x45AD9C72;    // float 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b4;    // int 5556

    ftintrp.l.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrp.l.d
    li.d t0, 0x4225555555553917;    // double 45812984490.6115
    movgr2fr.d ft0, t0;
    li.d t3, 0xaaaaaaaab;    // int 45812984491

    ftintrp.l.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrz.w.s
    li.d t0, 0x45AD9C72;    // float 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b3;    // int 5555

    ftintrz.w.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrz.w.d
    li.d t0, 0x40B5B38E353F7CEE;    // double 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b3;    // int 5555

    ftintrz.w.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrz.l.s
    li.d t0, 0x45AD9C72;    // float 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b3;    // int 5555

    ftintrz.l.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrz.l.d
    li.d t0, 0x4225555555553917;    // double 45812984490.6115
    movgr2fr.d ft0, t0;
    li.d t3, 0xaaaaaaaaa;    // int 45812984490

    ftintrz.l.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrne.w.s
    li.d t0, 0x45AD9C72;    // float 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b4;    // int 5556

    ftintrne.w.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrne.w.d
    li.d t0, 0x40B5B38E353F7CEE;    // double 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b4;    // int 5556

    ftintrne.w.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrne.l.s
    li.d t0, 0x45AD9C72;    // float 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x15b4;    // int 5556

    ftintrne.l.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//ftintrne.l.d
    li.d t0, 0x4225555555550000;    // double 45812984490.5
    movgr2fr.d ft0, t0;
    li.d t3, 0xaaaaaaaaa;    // int 45812984490

    ftintrne.l.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//frint.s
    li.d t0, 0x45AD9C72;    // float 5555.5555
    movgr2fr.d ft0, t0;
    li.d t3, 0x45ada000;    // float 5556

    frint.s ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//frint.d
    li.d t0, 0x4225555555550000;    // double 45812984490.5
    movgr2fr.d ft0, t0;
    li.d t3, 0x4225555555540000;    // float 45812984490

    frint.d ft2, ft0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fmov.s
    li.w t3, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft3, t3;

    fmov.s ft2, ft3;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// fmov.d
    li.d t3, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft3, t3;

    fmov.d ft2, ft3;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// 备份fcc0寄存器的值到t7，浮点比较指令诊断完后还原
    movcf2gr t7, $fcc0;

// fsel
    li.w t3, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft3, t3;
    li.w t0, 0x402D70A4;    // float 3.14
    movgr2fr.w ft0, t0;
    movgr2cf $fcc0, zero;

    fsel ft2, ft3, ft0, $fcc0;
    movfr2gr.s t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// movgr2fr.w
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft0, t0;
    li.w t1, 0x4048f5c3;    // float 3.14
    movgr2fr.w ft1, t1;
// movfr2gr.s
    movfr2gr.s t2, ft0;
    movfr2gr.s t3, ft1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// movgr2fr.d
    li.d t0, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft0, t0;
    li.d t1, 0x40091EB851EB851F;    // double 3.14
    movgr2fr.d ft1, t1;
// movfr2gr.d
    movfr2gr.d t2, ft0;
    movfr2gr.d t3, ft1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// movgr2frh.w
    li.w t0, 0x4048f5c3;    // float 3.14
    movgr2frh.w ft0, t0;
    li.w t1, 0x4048f5c3;    // float 3.14
    movgr2frh.w ft1, t1;
// movfrh2gr.s
    movfrh2gr.s t2, ft0;
    movfrh2gr.s t3, ft1;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// movfcsr2gr
    li.w t2, 0x55555555;
    li.w t3, 0x55555555;
    movfcsr2gr t2, fcsr0;
1:
    la a0, 1b;
    beq t2, t3, erro_exit;

//movgr2fcsr
    movfcsr2gr t2, fcsr0;   //备份
    addi.w t1, t2, 0;
    ori t1, t1, 0x0f;
    movgr2fcsr fcsr0, t1;
    movfcsr2gr t3, fcsr0;
    movgr2fcsr fcsr0, t2;   // 还原
1:
    la a0, 1b;
    beq t2, t3, erro_exit;

// movcf2gr
    li.w t2, 0x55555555;
    li.w t3, 0x55555555;
    movcf2gr t2, $fcc0;
1:
    la a0, 1b;
    beq t2, t3, erro_exit;

//movgr2cf
    movcf2gr t2, $fcc0;   //备份
    addi.w t1, t2, 0;
    xori t1, t1, 0x01;
    movgr2cf $fcc0, t1;
    movcf2gr t3, $fcc0;
    movgr2cf $fcc0, t2;   // 还原
1:
    la a0, 1b;
    beq t2, t3, erro_exit;

// movcf2fr
    li.w t2, 0x4048F5C3;    // float 3.14
    li.w t3, 0x4048F5C3;    // float 3.14
    movcf2fr ft0, $fcc0;
    movfr2gr.s t2, ft0;
1:
    la a0, 1b;
    beq t2, t3, erro_exit;

// movfr2cf
    movcf2gr t0, $fcc0;    //备份
    movgr2cf $fcc0, zero;   //写0
    li.w t3, 1;
    movgr2fr.w ft3, t3;
    movfr2cf $fcc0, ft3;     //写1
    movcf2gr t2, $fcc0;
    movgr2cf $fcc0, t0;    // 还原
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//bceqz
	li.d t0, 0x1
	movgr2cf $fcc0, t0
	bceqz $fcc0, erro_exit

//bcnez
	movgr2cf $fcc0, zero;
	bcnez $fcc0, erro_exit;

// 浮点比较诊断结束，从t7还原fcc0
    movgr2cf $fcc0, t7;

//fld.s
	la t0, test_fvar;
	li.w t3, 0x12345678;
	movgr2fr.d ft2, zero;
	fld.s ft2, t0, 0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fld.d
	la t0, test_fvar;
	li.d t3, 0x9abcdef012345678;
	movgr2fr.d ft2, zero;
	fld.d ft2, t0, 0;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fst.s
	la t0, test_fvar;
	li.w t1, 0x12345678;
	movgr2fr.w ft2, t1;
	fst.s ft2, t0, 0x8;
    movfr2gr.d t2, ft2;
	ld.w t3, t0, 0x8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fst.d
	la t0, test_fvar;
	li.d t1, 0x5a5a5a5a5a5a5a5a;
	movgr2fr.d ft2, t1;
	fst.d ft2, t0, 0x8;
    movfr2gr.d t2, ft2;
	ld.d t3, t0, 0x8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fldx.s
	la t0, test_fvar;
	li.w t3, 0x12345678;
	movgr2fr.d ft2, zero;
	fldx.s ft2, t0, zero;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fldx.d
	la t0, test_fvar;
	li.d t3, 0x9abcdef012345678;
	movgr2fr.d ft2, zero;
	fldx.d ft2, t0, zero;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fstx.s
	la t0, test_fvar;
	li.w t1, 0x12345678;
	li.w t4, 0x8;
	movgr2fr.w ft2, t1;
	fstx.s ft2, t0, t4;
    movfr2gr.d t2, ft2;
	ld.w t3, t0, 0x8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fstx.d
	la t0, test_fvar;
	li.d t1, 0x5a5a5a5a5a5a5a5a;
	li.w t4, 0x8;
	movgr2fr.d ft2, t1;
	fstx.d ft2, t0, t4;
    movfr2gr.d t2, ft2;
	ld.d t3, t0, 0x8;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fldgt.s
	la t0, test_fvar;
	addi.d t1, t0, -0x8;
	li.w t3, 0x12345678;
	movgr2fr.d ft2, zero;
	fldgt.s ft2, t0, t1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fldle.s
	la t0, test_fvar;
	addi.d t1, t0, 0x8;
	li.w t3, 0x12345678;
	movgr2fr.d ft2, zero;
	fldle.s ft2, t0, t1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fldgt.d
	la t0, test_fvar;
	addi.d t1, t0, -0x8;
	li.d t3, 0x9abcdef012345678;
	movgr2fr.d ft2, zero;
	fldgt.d ft2, t0, t1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fldle.d
	la t0, test_fvar;
	addi.d t1, t0, 0x8;
	li.d t3, 0x9abcdef012345678;
	movgr2fr.d ft2, zero;
	fldle.d ft2, t0, t1;
    movfr2gr.d t2, ft2;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fstgt.s
	la t0, test_fvar;
	addi.d t0, t0, 0x8;
	addi.d t4, t0, -0x8;
	li.w t1, 0x12345678;
	movgr2fr.w ft2, t1;
	fstgt.s ft2, t0, t4;
    movfr2gr.d t2, ft2;
	ld.w t3, t0, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fstle.s
	la t0, test_fvar;
	addi.d t0, t0, 0x8;
	addi.d t4, t0, 0x8;
	li.w t1, 0x12345678;
	movgr2fr.w ft2, t1;
	fstle.s ft2, t0, t4;
    movfr2gr.d t2, ft2;
	ld.w t3, t0, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fstgt.d
	la t0, test_fvar;
	addi.d t0, t0, 0x8;
	addi.d t4, t0, -0x8;
	li.d t1, 0x9abcdef012345678;
	movgr2fr.d ft2, t1;
	fstgt.d ft2, t0, t4;
    movfr2gr.d t2, ft2;
	ld.d t3, t0, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

//fstle.d
	la t0, test_fvar;
	addi.d t0, t0, 0x8;
	addi.d t4, t0, 0x8;
	li.d t1, 0x9abcdef012345678;
	movgr2fr.d ft2, t1;
	fstle.d ft2, t0, t4;
    movfr2gr.d t2, ft2;
	ld.d t3, t0, 0;
1:
    la a0, 1b;
    bne t2, t3, erro_exit;

// __inst_float_arithmetic sucecess
    b success_exit;


success_exit:
    li.d a0, 0;
    jirl zero, ra, 0;

erro_exit:
    jirl zero, ra, 0
