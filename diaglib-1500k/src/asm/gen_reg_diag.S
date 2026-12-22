# --------------------------------------------------------------------------------------------------
# 合同需求:   R2.1 / R2.2：CPU 通用寄存器写模板回读
#             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
# --------------------------------------------------------------------------------------------------
#include "regdef.h"

#define REG_SIZE	0x8
#define DIAG_GENERAL_REG(reg, init, result) \
	addi.d reg, init, 0; \
	addi.d result, reg, 0; \
1: \
    la a0, 1b; \
    bne init, result, erro_exit;

#define DIAG_GEN_FLOAT_REG(reg, init, result) \
	movgr2fr.d reg, init; \
	movfr2gr.d result, reg; \
1: \
    la a0, 1b; \
    bne init, result, erro_exit;


.data
.align 4;
general_reg:
	.word 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf
	.word 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf
	.word 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf
	.word 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf


.text
.global __gen_reg_diag;
__gen_reg_diag:
/**************************通用寄存器诊断***************************/
    // r0寄存器诊断（特殊处理）
	li.d t0, 0x1;
	li.d t7, 0x0; //i = 0
	li.d t8, 64; //64
2:
	sll.d t1, t0, t7;
    addi.d $r0, t1, 0;
    bnez $r0, erro_exit;
	//t7++; t7 < 64 ?
	addi.d t7, t7, 0x1;
	bltu t7, t8, 2b;

	//保存 r0 ~ r31; 不包含: r0 is zero, r12 ~ r20 is t0 ~ t8, r22 is res
	la t0, general_reg;
	st.d ra, t0, REG_SIZE * 0;
	st.d tp, t0, REG_SIZE * 1;
	st.d sp, t0, REG_SIZE * 2;
	st.d a0, t0, REG_SIZE * 3;
	st.d a1, t0, REG_SIZE * 4;
	st.d a2, t0, REG_SIZE * 5;
	st.d a3, t0, REG_SIZE * 6;
	st.d a4, t0, REG_SIZE * 7;
	st.d a5, t0, REG_SIZE * 8;
	st.d a6, t0, REG_SIZE * 9;
	st.d a7, t0, REG_SIZE * 10;
	st.d fp, t0, REG_SIZE * 11;
	st.d s0, t0, REG_SIZE * 12;
	st.d s1, t0, REG_SIZE * 13;
	st.d s2, t0, REG_SIZE * 14;
	st.d s3, t0, REG_SIZE * 15;
	st.d s4, t0, REG_SIZE * 16;
	st.d s5, t0, REG_SIZE * 17;
	st.d s6, t0, REG_SIZE * 18;
	st.d s7, t0, REG_SIZE * 19;
	st.d s8, t0, REG_SIZE * 20;

	/* 全0, 1移位诊断 */
	// for(i = 0; i < 64; i++)
	li.d t0, 0x1;
	li.d t7, 0x0; //i = 0
	li.d t8, 64; //64
2:
	sll.d t1, t0, t7;

	DIAG_GENERAL_REG(ra, t1, t2);
	DIAG_GENERAL_REG(tp, t1, t2);
	DIAG_GENERAL_REG(sp, t1, t2);
	DIAG_GENERAL_REG(a0, t1, t2);
	DIAG_GENERAL_REG(a1, t1, t2);
	DIAG_GENERAL_REG(a2, t1, t2);
	DIAG_GENERAL_REG(a3, t1, t2);
	DIAG_GENERAL_REG(a4, t1, t2);
	DIAG_GENERAL_REG(a5, t1, t2);
	DIAG_GENERAL_REG(a6, t1, t2);
	DIAG_GENERAL_REG(a7, t1, t2);
	DIAG_GENERAL_REG(fp, t1, t2);
	DIAG_GENERAL_REG(s0, t1, t2);
	DIAG_GENERAL_REG(s1, t1, t2);
	DIAG_GENERAL_REG(s2, t1, t2);
	DIAG_GENERAL_REG(s3, t1, t2);
	DIAG_GENERAL_REG(s4, t1, t2);
	DIAG_GENERAL_REG(s5, t1, t2);
	DIAG_GENERAL_REG(s6, t1, t2);
	DIAG_GENERAL_REG(s7, t1, t2);
	DIAG_GENERAL_REG(s8, t1, t2);

	//t7++; t7 < 64 ?
	addi.d t7, t7, 0x1;
	bltu t7, t8, 2b;

	// for(i = 0; i < 64; i++)
	li.d s0, 0x1;
	li.d s7, 0x0; //i = 0
	li.d s8, 64; //64
2:
	sll.d s1, s0, s7;

	DIAG_GENERAL_REG(t0, s1, s2);
	DIAG_GENERAL_REG(t1, s1, s2);
	DIAG_GENERAL_REG(t2, s1, s2);
	DIAG_GENERAL_REG(t3, s1, s2);
	DIAG_GENERAL_REG(t4, s1, s2);
	DIAG_GENERAL_REG(t5, s1, s2);
	DIAG_GENERAL_REG(t6, s1, s2);
	DIAG_GENERAL_REG(t7, s1, s2);
	DIAG_GENERAL_REG(t8, s1, s2);

	//t7++; t7 < 64 ?
	addi.d s7, s7, 0x1;
	bltu s7, s8, 2b;

	/* 全1, 0移位诊断 */
	// for(i = 0; i < 64; i++)
	li.d t0, 0x7fffffffffffffff;
	li.d t7, 0x0; //i = 0
	li.d t8, 64; //64
2:
	rotr.d t1, t0, t7;

	DIAG_GENERAL_REG(ra, t1, t2);
	DIAG_GENERAL_REG(tp, t1, t2);
	DIAG_GENERAL_REG(sp, t1, t2);
	DIAG_GENERAL_REG(a0, t1, t2);
	DIAG_GENERAL_REG(a1, t1, t2);
	DIAG_GENERAL_REG(a2, t1, t2);
	DIAG_GENERAL_REG(a3, t1, t2);
	DIAG_GENERAL_REG(a4, t1, t2);
	DIAG_GENERAL_REG(a5, t1, t2);
	DIAG_GENERAL_REG(a6, t1, t2);
	DIAG_GENERAL_REG(a7, t1, t2);
	DIAG_GENERAL_REG(fp, t1, t2);
	DIAG_GENERAL_REG(s0, t1, t2);
	DIAG_GENERAL_REG(s1, t1, t2);
	DIAG_GENERAL_REG(s2, t1, t2);
	DIAG_GENERAL_REG(s3, t1, t2);
	DIAG_GENERAL_REG(s4, t1, t2);
	DIAG_GENERAL_REG(s5, t1, t2);
	DIAG_GENERAL_REG(s6, t1, t2);
	DIAG_GENERAL_REG(s7, t1, t2);
	DIAG_GENERAL_REG(s8, t1, t2);

	//t7++; t7 < 64 ?
	addi.d t7, t7, 0x1;
	bltu t7, t8, 2b;

	// for(i = 0; i < 64; i++)
	li.d s0, 0x7fffffffffffffff;
	li.d s7, 0x0; //i = 0
	li.d s8, 64; //64
2:
	rotr.d s1, s0, s7;

	DIAG_GENERAL_REG(t0, s1, s2);
	DIAG_GENERAL_REG(t1, s1, s2);
	DIAG_GENERAL_REG(t2, s1, s2);
	DIAG_GENERAL_REG(t3, s1, s2);
	DIAG_GENERAL_REG(t4, s1, s2);
	DIAG_GENERAL_REG(t5, s1, s2);
	DIAG_GENERAL_REG(t6, s1, s2);
	DIAG_GENERAL_REG(t7, s1, s2);
	DIAG_GENERAL_REG(t8, s1, s2);

	//t7++; t7 < 64 ?
	addi.d s7, s7, 0x1;
	bltu s7, s8, 2b;

	//恢复 r0 ~ r31; 不包含: r0 is zero, r12 ~ r20 is t0 ~ t8, r22 is res
	la t0, general_reg;
	ld.d ra, t0, REG_SIZE * 0;
	ld.d tp, t0, REG_SIZE * 1;
	ld.d sp, t0, REG_SIZE * 2;
	ld.d a0, t0, REG_SIZE * 3;
	ld.d a1, t0, REG_SIZE * 4;
	ld.d a2, t0, REG_SIZE * 5;
	ld.d a3, t0, REG_SIZE * 6;
	ld.d a4, t0, REG_SIZE * 7;
	ld.d a5, t0, REG_SIZE * 8;
	ld.d a6, t0, REG_SIZE * 9;
	ld.d a7, t0, REG_SIZE * 10;
	ld.d fp, t0, REG_SIZE * 11;
	ld.d s0, t0, REG_SIZE * 12;
	ld.d s1, t0, REG_SIZE * 13;
	ld.d s2, t0, REG_SIZE * 14;
	ld.d s3, t0, REG_SIZE * 15;
	ld.d s4, t0, REG_SIZE * 16;
	ld.d s5, t0, REG_SIZE * 17;
	ld.d s6, t0, REG_SIZE * 18;
	ld.d s7, t0, REG_SIZE * 19;
	ld.d s8, t0, REG_SIZE * 20;


/**************************浮点通用寄存器诊断***************************/

	la t0, general_reg;

	//保存 f0 ~ f31; 不包含: ft0 ~ ft1520 is t8 ~ t23
	la t0, general_reg;
	fst.d fa0, t0, REG_SIZE * 0;
	fst.d fa1, t0, REG_SIZE * 1;
	fst.d fa2, t0, REG_SIZE * 2;
	fst.d fa3, t0, REG_SIZE * 3;
	fst.d fa4, t0, REG_SIZE * 4;
	fst.d fa5, t0, REG_SIZE * 5;
	fst.d fa6, t0, REG_SIZE * 6;
	fst.d fa7, t0, REG_SIZE * 7;
	fst.d fs1, t0, REG_SIZE * 8;
	fst.d fs2, t0, REG_SIZE * 9;
	fst.d fs3, t0, REG_SIZE * 10;
	fst.d fs4, t0, REG_SIZE * 11;
	fst.d fs5, t0, REG_SIZE * 12;
	fst.d fs6, t0, REG_SIZE * 13;
	fst.d fs7, t0, REG_SIZE * 14;

	/* 全0, 1移位诊断 */
	// for(i = 0; i < 64; i++)
	li.d t0, 0x1;
	li.d t7, 0x0; //i = 0
	li.d t8, 64; //64
2:
	sll.d t1, t0, t7;

	DIAG_GEN_FLOAT_REG(fa0, t1, t2);
	DIAG_GEN_FLOAT_REG(fa1, t1, t2);
	DIAG_GEN_FLOAT_REG(fa2, t1, t2);
	DIAG_GEN_FLOAT_REG(fa3, t1, t2);
	DIAG_GEN_FLOAT_REG(fa4, t1, t2);
	DIAG_GEN_FLOAT_REG(fa5, t1, t2);
	DIAG_GEN_FLOAT_REG(fa6, t1, t2);
	DIAG_GEN_FLOAT_REG(fa7, t1, t2);
	DIAG_GEN_FLOAT_REG(ft0, t1, t2);
	DIAG_GEN_FLOAT_REG(ft1, t1, t2);
	DIAG_GEN_FLOAT_REG(ft2, t1, t2);
	DIAG_GEN_FLOAT_REG(ft3, t1, t2);
	DIAG_GEN_FLOAT_REG(ft4, t1, t2);
	DIAG_GEN_FLOAT_REG(ft5, t1, t2);
	DIAG_GEN_FLOAT_REG(ft6, t1, t2);
	DIAG_GEN_FLOAT_REG(ft7, t1, t2);
	DIAG_GEN_FLOAT_REG(ft8, t1, t2);
	DIAG_GEN_FLOAT_REG(ft9, t1, t2);
	DIAG_GEN_FLOAT_REG(ft10, t1, t2);
	DIAG_GEN_FLOAT_REG(ft11, t1, t2);
	DIAG_GEN_FLOAT_REG(ft12, t1, t2);
	DIAG_GEN_FLOAT_REG(ft13, t1, t2);
	DIAG_GEN_FLOAT_REG(ft14, t1, t2);
	DIAG_GEN_FLOAT_REG(ft15, t1, t2);
	DIAG_GEN_FLOAT_REG(fs0, t1, t2);
	DIAG_GEN_FLOAT_REG(fs1, t1, t2);
	DIAG_GEN_FLOAT_REG(fs2, t1, t2);
	DIAG_GEN_FLOAT_REG(fs3, t1, t2);
	DIAG_GEN_FLOAT_REG(fs4, t1, t2);
	DIAG_GEN_FLOAT_REG(fs5, t1, t2);
	DIAG_GEN_FLOAT_REG(fs6, t1, t2);
	DIAG_GEN_FLOAT_REG(fs7, t1, t2);

	//t7++; t7 < 64 ?
	addi.d t7, t7, 0x1;
	bltu t7, t8, 2b;

	/* 全1, 0移位诊断 */
	// for(i = 0; i < 64; i++)
	li.d t0, 0x7fffffffffffffff;
	li.d t7, 0x0; //i = 0
	li.d t8, 64; //64
2:
	rotr.d t1, t0, t7;

	DIAG_GEN_FLOAT_REG(fa0, t1, t2);
	DIAG_GEN_FLOAT_REG(fa1, t1, t2);
	DIAG_GEN_FLOAT_REG(fa2, t1, t2);
	DIAG_GEN_FLOAT_REG(fa3, t1, t2);
	DIAG_GEN_FLOAT_REG(fa4, t1, t2);
	DIAG_GEN_FLOAT_REG(fa5, t1, t2);
	DIAG_GEN_FLOAT_REG(fa6, t1, t2);
	DIAG_GEN_FLOAT_REG(fa7, t1, t2);
	DIAG_GEN_FLOAT_REG(ft0, t1, t2);
	DIAG_GEN_FLOAT_REG(ft1, t1, t2);
	DIAG_GEN_FLOAT_REG(ft2, t1, t2);
	DIAG_GEN_FLOAT_REG(ft3, t1, t2);
	DIAG_GEN_FLOAT_REG(ft4, t1, t2);
	DIAG_GEN_FLOAT_REG(ft5, t1, t2);
	DIAG_GEN_FLOAT_REG(ft6, t1, t2);
	DIAG_GEN_FLOAT_REG(ft7, t1, t2);
	DIAG_GEN_FLOAT_REG(ft8, t1, t2);
	DIAG_GEN_FLOAT_REG(ft9, t1, t2);
	DIAG_GEN_FLOAT_REG(ft10, t1, t2);
	DIAG_GEN_FLOAT_REG(ft11, t1, t2);
	DIAG_GEN_FLOAT_REG(ft12, t1, t2);
	DIAG_GEN_FLOAT_REG(ft13, t1, t2);
	DIAG_GEN_FLOAT_REG(ft14, t1, t2);
	DIAG_GEN_FLOAT_REG(ft15, t1, t2);
	DIAG_GEN_FLOAT_REG(fs0, t1, t2);
	DIAG_GEN_FLOAT_REG(fs1, t1, t2);
	DIAG_GEN_FLOAT_REG(fs2, t1, t2);
	DIAG_GEN_FLOAT_REG(fs3, t1, t2);
	DIAG_GEN_FLOAT_REG(fs4, t1, t2);
	DIAG_GEN_FLOAT_REG(fs5, t1, t2);
	DIAG_GEN_FLOAT_REG(fs6, t1, t2);
	DIAG_GEN_FLOAT_REG(fs7, t1, t2);

	//t7++; t7 < 64 ?
	addi.d t7, t7, 0x1;
	bltu t7, t8, 2b;

	//恢复 f0 ~ f31; 不包含: ft0 ~ ft1520 is t8 ~ t23
	la t0, general_reg;
	fld.d fa0, t0, REG_SIZE * 0;
	fld.d fa1, t0, REG_SIZE * 1;
	fld.d fa2, t0, REG_SIZE * 2;
	fld.d fa3, t0, REG_SIZE * 3;
	fld.d fa4, t0, REG_SIZE * 4;
	fld.d fa5, t0, REG_SIZE * 5;
	fld.d fa6, t0, REG_SIZE * 6;
	fld.d fa7, t0, REG_SIZE * 7;
	fld.d fs1, t0, REG_SIZE * 8;
	fld.d fs2, t0, REG_SIZE * 9;
	fld.d fs3, t0, REG_SIZE * 10;
	fld.d fs4, t0, REG_SIZE * 11;
	fld.d fs5, t0, REG_SIZE * 12;
	fld.d fs6, t0, REG_SIZE * 13;
	fld.d fs7, t0, REG_SIZE * 14;


success_exit:
    li.d a0, 0;
    jirl zero, ra, 0;

erro_exit:
    li.d a0, 1;
    jirl zero, ra, 0;
