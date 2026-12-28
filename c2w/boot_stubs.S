@ cp15 helpers, control register copy goes to save_r0
@ SMALL drops the ones nobody calls

    .text
    .arm

    .macro push2
    sub     sp, sp, #4
    str     r0, [sp]
    sub     sp, sp, #4
    str     r1, [sp]
    .endm

    .macro pop2
    ldr     r1, =save_r0
    str     r0, [r1]
    ldr     r1, [sp]
    add     sp, sp, #4
    ldr     r0, [sp]
    add     sp, sp, #4
    bx      lr
    .endm

    .macro func name
    .global \name
    .type \name, %function
\name:
    .endm

    .macro ctrl_clear bit
    push2
    mrc     p15, 0, r0, c1, c0, 0
    bic     r0, r0, #\bit
    mcr     p15, 0, r0, c1, c0, 0
    pop2
    .endm

.ifndef SMALL
func MCP_FlushDCache
    push2
tci_loop:
    mrc     p15, 0, apsr_nzcv, c7, c10, 3
    bne     tci_loop
    pop2

func MCP_DisableDCache
    ctrl_clear 0x4
.endif

func MCP_DisableICache
    ctrl_clear 0x1000

func MCP_InvalidateICache
    mov     r0, #0
    mcr     p15, 0, r0, c7, c5, 0
    bx      lr

.ifndef SMALL
func MCP_DisableMMU
    ctrl_clear 0x1
.endif

func MCP_DisableInt
    mrs     r1, cpsr
    and     r0, r1, #0xc0
    orr     r1, r1, #0xc0
    msr     cpsr_c, r1
    bx      lr

save_r0:
    .word   0
    .ltorg

    @ wait for interrupt
    .section .text.lowpower, "ax"
func MCPLowPowerCommand
    sub     sp, sp, #4
    str     r0, [sp]
    mcr     p15, 0, r0, c7, c0, 4
    ldr     r0, [sp]
    add     sp, sp, #4
    bx      lr
