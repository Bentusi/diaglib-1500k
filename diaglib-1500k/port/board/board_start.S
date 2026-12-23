# --------------------------------------------------------------------------------------------------
# 文件说明:   board_start.S
#             板端极简启动入口（LoongArch64）：设置诊断程序栈、清空 .bss、跳转到 main()。
#             默认只在 Makefile.board 的独立板端可执行程序构建中使用；接入真实板级工程时，
#             可用 BOARD_SRCS/BOARD_LDS 变量替换成 BSP 自带的启动文件与链接脚本。
# 合同需求:   交付-1/交付-2 板端应用可执行程序的启动流程
# --------------------------------------------------------------------------------------------------
    .section .text._start, "ax", @progbits
    .globl _start
    .type _start, @function

_start:
    la.local $sp, _stack_top
    move     $fp, $zero
    move     $ra, $zero

    la.local $t0, __bss_start
    la.local $t1, __bss_end
bss_loop:
    bgeu    $t0, $t1, bss_done
    st.d    $zero, $t0, 0
    addi.d  $t0, $t0, 8
    b       bss_loop
bss_done:
    bl      main

halt_loop:
    b       halt_loop

    .size _start, .-_start
