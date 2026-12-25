/**************************************************************************************************
 * Filename:   board.lds
 * Purpose:    板端极简程序链接脚本：把代码、只读数据、数据、bss、诊断 RAM 工作区和栈
 *             放进同一段连续 RAM。链接地址默认 0x9000000000800000（2026-12 板测确认需与 bootloader 错开，0x200000 处有冲突），可通过链接参数
 *             --defsym=BOARD_RAM_BASE=... 覆盖；RAM 总长由 BOARD_RAM_SIZE 控制。
 *
 *             段落约定（与 port/diag_port_template.c 对应）：
 *               __text_start ~ __text_end   常量区 CRC 监测范围（代码段 + 只读数据）
 *               _ram_diag_start ~ _ram_diag_end  诊断库独占的 64KB RAM 工作区
 *               _stack_top                  启动入口设置的初始栈顶（栈向下增长）
 * 合同需求:   交付-1 调度与工作区隔离：为端口提供诊断独占 RAM/ROM 区间符号
 **************************************************************************************************/

OUTPUT_ARCH(loongarch)
ENTRY(_start)

PROVIDE(BOARD_RAM_BASE = 0x9000000000800000);
PROVIDE(BOARD_RAM_SIZE = 0x200000);

PHDRS
{
    text PT_LOAD FLAGS(5); /* 代码与只读数据：读 + 执行 */
    data PT_LOAD FLAGS(6); /* 数据、工作区与栈：读 + 写 */
}

SECTIONS
{
    . = BOARD_RAM_BASE;
    __text_start = .;

    .text : ALIGN(16)
    {
        KEEP(*(.text._start))
        *(.text .text.*)
    } :text

    .rodata : ALIGN(16)
    {
        *(.rodata .rodata.* .srodata .srodata.*)
    } :text

    . = ALIGN(8);
    __text_end = .;

    .data : ALIGN(16)
    {
        *(.data .data.* .sdata .sdata.*)
    } :data

    .got : ALIGN(8)
    {
        *(.got .got.*)
    } :data

    .bss (NOLOAD) : ALIGN(16)
    {
        __bss_start = .;
        *(.sbss .sbss.* .bss .bss.* COMMON)
        . = ALIGN(8);
        __bss_end = .;
    } :data

    .diag_ram (NOLOAD) : ALIGN(16)
    {
        _ram_diag_start = .;
        . += 0x10000;
        _ram_diag_end = .;
    } :data

    .stack (NOLOAD) : ALIGN(16)
    {
        . += 0x10000;
        _stack_top = .;
    } :data

    __ram_end = .;
    ASSERT(__ram_end <= (BOARD_RAM_BASE + BOARD_RAM_SIZE), "board RAM overflow")
}
