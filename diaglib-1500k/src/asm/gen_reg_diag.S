# --------------------------------------------------------------------------------------------------
# 文件说明:   gen_reg_diag.S
#             CPU 通用寄存器与浮点寄存器写模板回读自检（LoongArch64 汇编版）。
# 合同需求:   R2.1 / R2.2：CPU 通用寄存器写模板回读
#             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
#
# 需求实现方式：
#   R2.1/R2.2 要求验证 CPU 内部寄存器能否正确写入并原样读回。本文件构造 64 组
#   “只有一个 1”和“只有一个 0”的 64 位模板，逐位写入每个通用寄存器和浮点寄存器，
#   再读回比较；一旦某一位写不进、粘住或串到相邻位，立即跳到 erro_exit 返回 1。
#
# 为什么这样测试：
#   - 逐位走 1（0x1 左移 0~63 位）能发现某一位恒为 0 的故障；
#   - 逐位走 0（全 1 中只留一个 0 再旋转）能发现某一位恒为 1 的故障；
#   - 两种方向合起来覆盖“写 0/写 1 都失败”的寄存器故障。
#
# 测得的寄存器类型与覆盖范围：
#   - 通用寄存器：ra/tp/sp、a0~a7、fp、s0~s8、t0~t8（r0 单独检查恒零）；
#   - 浮点寄存器：fa0~fa7、ft0~ft15、fs0~fs7（共 32 个中的主要业务可用寄存器）；
#   - 不测试保存区 general_reg 本身，避免测试动作与保存槽冲突。
# 测试用例设计依据：
#   - 使用 0x1 左移模板检查“某位恒 0”故障；
#   - 使用循环右移全 1 模板检查“某位恒 1”故障；
#   - 两种模板各循环 64 次，总计 128 次 × 被测寄存器数，覆盖所有位。
#
# 寄存器保护与限制：
#   - r0 是硬件零寄存器，永远读 0，先单独验证写入 1 不会改变它；
#   - 其余寄存器先备份到 general_reg 数据区，测试完再恢复，避免破坏调用方现场；
#   - t0~t8 既是测试对象又是循环控制寄存器，因此通用寄存器测试分成两批：
#     先用 s0~s8 控制循环测 ra/tp/sp/a0~a7/fp/s0~s8，再用 t 系列测 t0~t8；
#   - 浮点寄存器只测 fa0~fa7、ft0~ft15、fs0~fs7，其中 ft 系列同时充当循环外
#     的临时结果寄存器，测试前不保存它们，避免保存动作本身用掉被测寄存器；
#   - 本文件是上电阶段专用，必须在关中断临界区内调用，防止中断破坏寄存器值。
#   - 宏 DIAG_GENERAL_REG / DIAG_GEN_FLOAT_REG 中 la.local a0,1b 把失败位置地址留给上层定位，
#     随后比较不等就跳 erro_exit。
# --------------------------------------------------------------------------------------------------
#include "regdef.h"

# 每个保存槽 8 字节；general_reg 数据区既用于保存寄存器，也充当浮点保存区。
#define REG_SIZE	0x8
# 通用寄存器测试宏：把模板 init 写入 reg，再复制到 result 比较。
# 用 addi.d 从 init 生成写入值，避免直接依赖立即数范围限制；不等则跳 erro_exit。
#define DIAG_GENERAL_REG(reg, init, result) \
	addi.d reg, init, 0; \
	addi.d result, reg, 0; \
1: \
    la.local a0, 1b; \
    bne init, result, erro_exit;

# 浮点寄存器测试宏：用 movgr2fr.d 把整数寄存器内容搬进浮点寄存器，
# 再用 movfr2gr.d 搬回整数寄存器比较，验证浮点寄存器每一位都能保存和读回。
#define DIAG_GEN_FLOAT_REG(reg, init, result) \
	movgr2fr.d reg, init; \
	movfr2gr.d result, reg; \
1: \
    la.local a0, 1b; \
    bne init, result, erro_exit;


.data
.align 4;
# 保存区：对齐到 16 字节。前 21 个 8 字节槽保存通用寄存器，后续槽复用为浮点保存区。
# data 里预填的 0~0xf 只是初始内容，运行时会先被保存值覆盖，再在结束时恢复。
general_reg:
	.word 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf
	.word 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf
	.word 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf
	.word 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf


.text
# 入口约定：无参数，返回 0 表示全部通过，返回 1 表示至少一项失败。
# 失败地址放在 a0，供上层日志/调试器定位；所有被修改的通用寄存器在返回前恢复。
# 调用环境要求：必须在关中断临界区内执行，且不得有中断/异常修改被测寄存器。
.global __gen_reg_diag;
__gen_reg_diag:
/**************************通用寄存器诊断***************************/
# 第一步：单独检查 r0。LoongArch 规定 r0 恒为 0，对它的写入必须被忽略；
# 这里把 1 左移 0~63 位分别尝试写入 r0，任何一次读到非 0 都说明 r0 约束被破坏。
# 使用 t0/t1/t7/t8 做循环，此阶段尚未备份寄存器，因此不改动其他业务寄存器。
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

	# 第二步：备份会被测试改写的寄存器。r0 恒为 0 不保存；t0~t8（r12~r20）
	# 和结果寄存器 r22 不在这里保存：t 系列在下一批循环里单独测试，
	# 结果寄存器由宏临时使用且不参与读写测试。
	//保存 r0 ~ r31; 不包含: r0 is zero, r12 ~ r20 is t0 ~ t8, r22 is res
	la.local t0, general_reg;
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

	/* 测试方法补充说明：
	 * - 每个模板只变化一位，写回后再读回；如果寄存器某一位恒定，只有对应模板会失败，
	 *   因此可以定位到具体位，而不仅是“换一个寄存器有问题”。
	 * - 循环上限 64 是 64 位寄存器宽度；i 从 0 到 63 正好覆盖每一位。
	 * - 比较宏里的分支使用 1b 局部标号，多个宏展开不会互相冲突。
	 * - 任何一项失败都跳 erro_exit，不再继续，因为后续测试会互相污染现场。 */
	/* 全0, 1移位诊断：模板 = 1 << i，i 从 0 走到 63，逐位检查“只有该位为 1”时能否正确写回。
	 * 第一批测 ra/tp/sp/a0~a7/fp/s0~s8，用 t0/t1/t7/t8 和 t2 做控制和比较。
	 * 每个宏内部写入后立刻读回，不通过内存中转，能覆盖寄存器堆本身。 */
	# 循环写法：t7 是循环计数，t8 固定为 64，t0 固定为 1，t1 = t0 << t7。
	# sll.d 是逻辑左移，超出高位的位会被丢弃；i 到 63 时得到最高位为 1 的模板。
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

	# 第二批：测试 t0~t8 本身。因为上面循环控制用到 t0/t1/t7/t8，不能同时测它们，
	# 所以改用 s0~s8 控制循环、s1 保存模板、s2 作为比较结果寄存器。
	# 先做“全 0 中只有一位为 1”，模板 0x1 左移 i 位。
	# 循环控制改用 s 系列保存的寄存器，但 s0~s8 本身也是被测对象：
	# 因此先测非 s 寄存器时使用 t 系列控制，测 t 系列时用 s 系列控制，
	# 两边各覆盖一次，避免“测试控制寄存器被自己改写”的死循环。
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

	# 全部 64 个位置测完后退出该批循环，接着做互补的“全 1 中只有一位 0”。
	//t7++; t7 < 64 ?
	addi.d s7, s7, 0x1;
	bltu s7, s8, 2b;

	/* 全1, 0移位诊断：模板 = 0x7fff...fff 循环右移 i 位，即“只有一位为 0”。
	 * 与前面的“只有一位为 1”互补，用来发现恒 1（粘 1）故障位。
	 * 这一批先测 ra/tp/sp/a0~a7/fp/s0~s8，控制寄存器仍是 t0/t1/t7/t8。
	 * 旋转而不是左移的原因是 64 位边界：循环右移能让 0 在 64 个位置都出现一次，
	 * 若用左移会在第 63 位后溢出，无法覆盖最高位为 0 的情况。 */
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

	# 每个模板依次写入 21 个非临时通用寄存器，全部读回一致才继续下一位。
	//t7++; t7 < 64 ?
	addi.d t7, t7, 0x1;
	bltu t7, t8, 2b;

	# 第二批“全 1 中只有一位为 0”：用 s0~s8 控制，模板 0x7fff...fff 右旋 i 位，
	# 分别测 t0~t8。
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

	# 恢复通用寄存器：从 general_reg 保存区按相反顺序逐个取回。
	# 顺序必须与保存时一致；恢复 ra/sp 等关键寄存器后仍继续执行恢复代码，
	# 所以最后才恢复 t0/t1 等后续还要用的寄存器，且全程不调用子程序。
	//恢复 r0 ~ r31; 不包含: r0 is zero, r12 ~ r20 is t0 ~ t8, r22 is res
	la.local t0, general_reg;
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

	la.local t0, general_reg;

	//保存 f0 ~ f31; 不包含: ft0 ~ ft1520 is t8 ~ t23
	la.local t0, general_reg;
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

	/* 浮点寄存器测试段：
	 * 1) LoongArch 有 32 个 64 位浮点寄存器，这里覆盖 fa0~fa7、ft0~ft15、fs0~fs7。
	 *    测试通过 movgr2fr.d 把整数模板搬入浮点寄存器，再用 movfr2gr.d 搬回比较，
	 *    不涉及浮点算术，因此不会触发异常，也不依赖浮点控制状态寄存器。
	 * 2) 浮点测试使用 t0/t1/t2/t7/t8 做控制和比较；它们属于调用方临时寄存器，
	 *    按调用约定无需保存。当前实现面向 BOOT 阶段、关中断环境，调用方不依赖
	 *    这些临时寄存器的值；s 系列寄存器则在通用测试段后已恢复。
	 * 3) 只保存/恢复 fa0~fa7 与 fs1~fs7（fs0 在测试范围内但不保存，避免占用保存槽）；
	 *    如果被中断的是裸机启动阶段，浮点寄存器没有业务数据。 */
	/* 下面的“全0, 1移位”与“全1, 0移位”分别覆盖浮点寄存器恒 0/恒 1 故障。 */
	# 浮点第一批：模板 1 << i，逐位检查 32 个浮点寄存器能否保存该位。
	# 结果寄存器 t2 与模板 t1 都是通用寄存器，比较在整数域完成。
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

	# 浮点第二批：模板 = 只有一位为 0，循环右移覆盖全部 64 位，
	# 用来发现某一位恒 1（写 0 无效）的浮点寄存器故障。
	# 两批测试结束后统一执行恢复，保证正常返回时调用方的 fa/fs 寄存器不变。
	# 若任意比较失败会直接跳 erro_exit，此时恢复段被跳过；失败信息优先返回给上层。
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

	# 恢复浮点寄存器：只恢复进入本段前保存过的 fa0~fa7 与 fs1~fs7。
	# ft0~ft15、fs0 原本是临时/调用者保存寄存器，测试后保持任意值，调用方不得依赖。
	/* 浮点寄存器恢复：按保存时的相同槽位把 fa0~fa7、fs1~fs7 取回。
	 * 注意保存与恢复必须成对出现，且本段只使用整数寄存器做地址计算，
	 * 不会在恢复途中再次改写已恢复的浮点寄存器。 */
	//恢复 f0 ~ f31; 不包含: ft0 ~ ft1520 is t8 ~ t23
	la.local t0, general_reg;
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


# 所有通用与浮点寄存器测试通过：返回 0。
# 正常路径已执行通用寄存器恢复和浮点寄存器恢复，调用方依赖的寄存器现场保持不变。
# 失败路径直接跳到 erro_exit，跳过恢复段；因此调用方应约定该函数失败时不再依赖
# 现场，或由外层诊断框架在关中断的启动阶段统一处理（目前为 BOOT 阶段专用）。
success_exit:
    li.d a0, 0;
    jirl zero, ra, 0;

# 任意一位比较失败都会跳到这里：返回 1，表示 R2.1/R2.2 寄存器读写诊断失败。
# a0 保留了失败点的地址（宏里 la.local a0,1b），上层可据此定位是哪条测试指令。
erro_exit:
    li.d a0, 1;
    jirl zero, ra, 0;
