/* CH32H417 32 KiB XIP USBFS WinUSB + CherryFlash Bootloader Linker Script.
 *
 * Strictly executes XIP from Flash [0x00000000, 0x00008000) and places all
 * runtime RAM (including .data.ramcode) inside [0x20140000, 0x2017E000) so
 * V3F RAM_CODE (0x20100000), RAM_LOAD (0x20120000), OTA_HANDOFF (0x2017EE00),
 * and upper dual-core shared SRAM are never touched. */
ENTRY( _start )

__stack_size = 8192;
PROVIDE( _stack_size = __stack_size );

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 32K
    RAM   (xrw) : ORIGIN = 0x20140000, LENGTH = 248K
}

SECTIONS
{
    .init :
    {
        _sinit = .;
        . = ALIGN(4);
        KEEP(*(SORT_NONE(.init)))
        . = ALIGN(4);
        KEEP(*(SORT_NONE(.handle_reset)))
        . = ALIGN(4);
        _einit = .;
        . = ORIGIN(FLASH) + 0x400;
    } >FLASH AT>FLASH =0xFFFFFFFF

    /* 1 KiB aligned vector table for QingKe V3F mtvec mode 3 (pure XIP: VMA == LMA == 0x400) */
    .vector ORIGIN(FLASH) + 0x400 : AT(ORIGIN(FLASH) + 0x400)
    {
        KEEP(*(.vector))
        KEEP(*(SORT_NONE(.vector_handler)))
        . = ALIGN(4);
    } >FLASH

    ASSERT(LOADADDR(.init) + SIZEOF(.init) <= ORIGIN(FLASH) + 0x400,
           "BootLoader .init overlaps .vector at 0x400!")
    ASSERT(LOADADDR(.vector) == ORIGIN(FLASH) + 0x400,
           "BootLoader .vector LMA must equal VMA (0x400)!")

    .text :
    {
        . = ALIGN(4);
        *(.text)
        *(.text.*)
        *(.rodata)
        *(.rodata*)
        *(.sdata2.*)
        *(.gnu.linkonce.t.*)
        . = ALIGN(4);
        PROVIDE( _etext = . );
    } >FLASH AT>FLASH

    .dalign :
    {
        . = ALIGN(4);
        PROVIDE( _data_vma = . );
    } >RAM AT>FLASH

    .dlalign :
    {
        . = ALIGN(4);
        PROVIDE( _data_lma = . );
    } >FLASH AT>FLASH

    .data :
    {
        . = ALIGN(4);
        *(.gnu.linkonce.r.*)
        *(.data .data.*)
        *(.gnu.linkonce.d.*)
        . = ALIGN(8);
        PROVIDE( __global_pointer$ = . + 0x800 );
        *(.sdata .sdata.*)
        *(.sdata2.*)
        *(.gnu.linkonce.s.*)
        . = ALIGN(8);
        *(.srodata.cst16)
        *(.srodata.cst8)
        *(.srodata.cst4)
        *(.srodata.cst2)
        *(.srodata .srodata.*)
        . = ALIGN(4);
        PROVIDE( _edata = . );
    } >RAM AT>FLASH

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        PROVIDE( _sbss = . );
        *(.sbss*)
        *(.gnu.linkonce.sb.*)
        *(.bss*)
        *(.gnu.linkonce.b.*)
        *(COMMON*)
        . = ALIGN(4);
        PROVIDE( _ebss = . );
    } >RAM

    PROVIDE( _end = _ebss );
    PROVIDE( end = . );

    .stack ORIGIN(RAM) + LENGTH(RAM) - __stack_size (NOLOAD) :
    {
        PROVIDE( _heap_end = . );
        . = ALIGN(4);
        PROVIDE( _susrstack = . );
        . = . + __stack_size;
        PROVIDE( _eusrstack = . );
    } >RAM

    ASSERT(LOADADDR(.data) + SIZEOF(.data) <= ORIGIN(FLASH) + LENGTH(FLASH),
           "BootLoader overflows 32 KiB FLASH slot!")
    ASSERT(_ebss <= _susrstack, "BootLoader RAM overlaps stack!")
}
