/* BL618 CH32-BL Bootloader 链接脚本（64 KiB 槽位，全 OCRAM 重定位执行）。
 *
 * Flash 布局：
 *   0x000000 - 0x000FFF ( 4 KiB) : .fw_header (BootROM bootheader_t，VMA=0x9FFFF000)
 *   0x001000 - 0x00FFFF (60 KiB) : .init + .init_code + .ram_code/.data LMA (XIP 0xA0000000)
 *
 * OCRAM 运行空间：
 *   0x62FC0400 - 0x63037FFF (479 KiB) : 全部 BL 代码、常量、数据、BSS 与 8 KiB 栈
 */
OUTPUT_ARCH( "riscv" )
ENTRY( __start )

MEMORY
{
    fw_header (rx)  : ORIGIN = 0x9FFFF000, LENGTH = 4K
    rom       (rx)  : ORIGIN = 0xA0000000, LENGTH = 60K
    ocram     (rwx) : ORIGIN = 0x62FC0400, LENGTH = 479K
}

SECTIONS
{
    .fw_header :
    {
        KEEP(*(.fw_header))
        . = ORIGIN(fw_header) + 4K;
    } > fw_header

    .init ORIGIN(rom) :
    {
        KEEP(*(SORT_NONE(.init)))
        . = ALIGN(4);
        *(.init_code .init_code.*)
        *rv_pmp*.o*(.text* .rodata* .srodata*)
        . = ALIGN(4);
    } > rom

    .ram_payload : ALIGN(4)
    {
        __ram_vma_start__ = .;
        *(.tcm_code .tcm_code.*)
        *(.sclock_rlt_code .sclock_rlt_code.*)
        *(.text .text.*)
        . = ALIGN(4);
        *(.tcm_const .tcm_const.*)
        *(.sclock_rlt_const .sclock_rlt_const.*)
        *(.rodata .rodata.*)
        *(.srodata .srodata.*)
        . = ALIGN(8);
        PROVIDE(__global_pointer$ = . + 0x800);
        *(.tcm_data .tcm_data.*)
        *(.data .data.*)
        *(.sdata .sdata.*)
        *(.sdata2 .sdata2.*)
        . = ALIGN(4);
        __ram_vma_end__ = .;
    } > ocram AT > rom

    __ram_load_start__ = LOADADDR(.ram_payload);

    .bss (NOLOAD) : ALIGN(4)
    {
        __bss_start__ = .;
        *(.sbss .sbss.*)
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(16);
        __bss_end__ = .;
    } > ocram

    .stack (NOLOAD) : ALIGN(16)
    {
        . = . + 0x2000; /* 8 KiB stack */
        __StackTop = .;
    } > ocram

    ASSERT(LOADADDR(.ram_payload) + SIZEOF(.ram_payload) <= ORIGIN(rom) + LENGTH(rom),
           "BL618 Bootloader overflows 60 KiB FLASH slot!")

    /DISCARD/ :
    {
        *(.eh_frame*)
        *(.gcc_except_table*)
    }
}
