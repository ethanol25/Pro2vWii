@ vectors, bss clear, stacks, then main

    .section .init, "ax"
    .arm
    .global _start
_start:
    b       iosReset
    .rept 7
    sub     pc, pc, #8
    .endr

word_set:
    cmp     r0, r1
    bcs     1f
    str     r2, [r0], r3
    b       word_set
1:  bx      lr

    .global iosReset
iosReset:
    mov     r0, #0
    mcr     p15, 0, r0, c7, c5, 0
    mcr     p15, 0, r0, c7, c6, 0
    @ icache on, alignment faults on
    mrc     p15, 0, r0, c1, c0, 0
    orr     r0, r0, #0x1000
    orr     r0, r0, #2
    mcr     p15, 0, r0, c1, c0, 0

    ldr     r0, =__bss_start
    ldr     r1, =__bss_end
    mov     r2, #0
    mov     r3, #4
    bl      word_set

    @ one stack for every mode
    .irp mode, 0xd3, 0xd2, 0xd1, 0xd7, 0xdb, 0xdf
    msr     cpsr_c, #\mode
    ldr     sp, =__stack_top
    .endr

    mov     lr, pc
    ldr     pc, =main
inf:
    b       inf
    .ltorg
