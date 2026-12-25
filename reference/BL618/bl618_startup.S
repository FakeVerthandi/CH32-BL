/* BL618 (E907 RISC-V) CH32-BL Bootloader 启动与精简中断分发。
 *
 * 全部 BL 代码/常量/数据经 .ram_code/.data 搬运至 OCRAM (0x62FC0400) 执行，
 * 避免擦写片上 XIP Flash 时的取指冲突。
 */

    .section .init, "ax", %progbits
    .align 2
    .globl __start
    .type __start, %function
__start:
.option push
.option norelax
    la      gp, __global_pointer$
.option pop
    csrci   mstatus, 8

    /* BL616/618 硅片启动检查（与官方 start.S 保持一致） */
    lui     a0, 0x20056
    lw      a1, 0xb0(a0)
    lui     a0, 0x40280
    lui     a2, 0xffff0
    and     a1, a1, a2
    bne     a0, a1, 1f
    j       .
1:
    /* 设置栈指针 */
    la      sp, __StackTop
    csrw    mscratch, sp

    /* 早期硬件初始化（TZC / PMP / Cache / CLIC / SRAM 配置，驻留 .init_code） */
    call    bl618_early_init

    /* 搬运 .ram_code + .data 从 Flash LMA 到 OCRAM VMA */
    la      a0, __ram_load_start__
    la      a1, __ram_vma_start__
    la      a2, __ram_vma_end__
    bgeu    a1, a2, 3f
2:
    lw      t0, 0(a0)
    sw      t0, 0(a1)
    addi    a0, a0, 4
    addi    a1, a1, 4
    bltu    a1, a2, 2b
3:
    /* 清零 .bss */
    la      a0, __bss_start__
    la      a1, __bss_end__
    bgeu    a0, a1, 5f
4:
    sw      zero, 0(a0)
    addi    a0, a0, 4
    bltu    a0, a1, 4b
5:
    /* 搬运完成：使能 I/D-Cache 后安装位于 OCRAM 的非向量模式中断入口 mtvec */
    fence   iorw, iorw
    call    bl618_cache_enable
    fence.i

    la      a0, bl618_trap_entry
    ori     a0, a0, 3
    csrw    mtvec, a0

    /* 跳转到 OCRAM 中的 main() */
    la      t0, main
    jalr    ra, t0
6:
    j       6b

    /* 位于 OCRAM 的精简 CLIC 非向量中断与异常入口 */
    .section .tcm_code.trap, "ax", %progbits
    .align 6
    .globl bl618_trap_entry
    .type bl618_trap_entry, %function
bl618_trap_entry:
    addi    sp, sp, -80
    sw      x1,   0(sp)
    sw      x5,   4(sp)
    sw      x6,   8(sp)
    sw      x7,  12(sp)
    sw      x10, 16(sp)
    sw      x11, 20(sp)
    sw      x12, 24(sp)
    sw      x13, 28(sp)
    sw      x14, 32(sp)
    sw      x15, 36(sp)
    sw      x16, 40(sp)
    sw      x17, 44(sp)
    sw      x28, 48(sp)
    sw      x29, 52(sp)
    sw      x30, 56(sp)
    sw      x31, 60(sp)
    csrr    t0, mepc
    csrr    t1, mcause
    sw      t0, 64(sp)
    sw      t1, 68(sp)

    mv      a0, t1
    call    bl618_trap_dispatch

    lw      t0, 64(sp)
    lw      t1, 68(sp)
    csrw    mepc, t0
    csrw    mcause, t1
    lw      x1,   0(sp)
    lw      x5,   4(sp)
    lw      x6,   8(sp)
    lw      x7,  12(sp)
    lw      x10, 16(sp)
    lw      x11, 20(sp)
    lw      x12, 24(sp)
    lw      x13, 28(sp)
    lw      x14, 32(sp)
    lw      x15, 36(sp)
    lw      x16, 40(sp)
    lw      x17, 44(sp)
    lw      x28, 48(sp)
    lw      x29, 52(sp)
    lw      x30, 56(sp)
    lw      x31, 60(sp)
    addi    sp, sp, 80
    mret
