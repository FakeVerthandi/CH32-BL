/* CH32H417 V3F XIP Bootloader Startup (pure Flash XIP, zero RAM_CODE copy).
 * Matches CH32H417 V3F vector table slot numbering exactly so SW_Handler (slot 14)
 * and USBFS_IRQHandler (slot 67) dispatch identically to EVT startup_ch32h417_v3f.S. */

    .section .init, "ax", @progbits
    .global _start
    .align 2
_start:
    j handle_reset

    .section .handle_reset, "ax", @progbits
    .global handle_reset
    .align 2
handle_reset:
.option push
.option norelax
    la gp, __global_pointer$
.option pop
    la sp, _eusrstack

    /* Copy .data (including .data.ramcode) from Flash LMA to RAM VMA */
    la a0, _data_lma
    la a1, _data_vma
    la a2, _edata
    bgeu a1, a2, 2f
1:
    lw t0, (a0)
    sw t0, (a1)
    addi a0, a0, 4
    addi a1, a1, 4
    bltu a1, a2, 1b
2:
    /* Clear .bss */
    la a0, _sbss
    la a1, _ebss
    bgeu a0, a1, 4f
3:
    sw zero, (a0)
    addi a0, a0, 4
    bltu a0, a1, 3b
4:
    /* Configure QingKe V3F CSRs identically to EVT startup */
    li t0, 0x123703E1
    csrw 0xBC0, t0
    li t0, 0x01
    csrw 0xBC1, t0
    li t0, 0x0B
    csrw 0x804, t0
    la t0, _vector_base
    ori t0, t0, 3
    csrw mtvec, t0
    /* Enable FPU + global IRQ (MPIE=1), drop to U-mode on mret (SW_Handler restores M-mode for APP jump) */
    li t0, 0x6088
    csrw mstatus, t0

    la t0, main
    csrw mepc, t0
    mret

    .section .vector, "ax", @progbits
    .align 10
_vector_base:
    .option norvc
    .word _start                    /* 0 */
    .word 0                         /* 1 */
    .word NMI_Handler               /* 2 */
    .word HardFault_Handler         /* 3 */
    .word 0                         /* 4 */
    .word Default_IRQHandler        /* 5  Ecall_M_Mode */
    .word 0                         /* 6 */
    .word 0                         /* 7 */
    .word Default_IRQHandler        /* 8  Ecall_U_Mode */
    .word Default_IRQHandler        /* 9  Break_Point */
    .word 0                         /* 10 */
    .word 0                         /* 11 */
    .word Default_IRQHandler        /* 12 SysTick0 */
    .word Default_IRQHandler        /* 13 SysTick1 */
    .word SW_Handler                /* 14 Software_IRQn */
    .word 0                         /* 15 */
    /* 16..66 (51 entries) */
    .rept 51
    .word Default_IRQHandler
    .endr
    .word USBFS_IRQHandler          /* 67 USBFS_IRQn */
    .word Default_IRQHandler        /* 68 USBFSWakeup_IRQn */
    .option rvc

    .section .text.vector_handler, "ax", @progbits
    .weak NMI_Handler
    .weak HardFault_Handler
    .weak SW_Handler
    .weak USBFS_IRQHandler
NMI_Handler:
HardFault_Handler:
SW_Handler:
USBFS_IRQHandler:
Default_IRQHandler:
1:
    j 1b
