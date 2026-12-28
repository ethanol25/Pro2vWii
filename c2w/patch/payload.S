@ stack switch, packed pad driver

    .include "pro2vwii_cfg.inc"

    .section .text.pro2vwii, "ax"
    .arm
    .global pro2vwii_patch
    .type pro2vwii_patch, %function
pro2vwii_patch:
    stmfd   sp!, {r4, lr}
    @ c2w only has about 1k left
    mov     r4, sp
.ifdef C2W_VC
    ldr     sp, =0x112ff000
.else
    ldr     sp, =pro2_stack_top
.endif
    bl      pro2vwii_inject
    mov     sp, r4
    ldmfd   sp!, {r4, lr}
    bx      lr
    .ltorg

    @ patch.c is thumb, no cp15 there
    .global clean_dcache
    .type clean_dcache, %function
clean_dcache:
    add     r1, r0, r1
    bic     r0, r0, #31
1:  cmp     r0, r1
    mcrlo   p15, 0, r0, c7, c10, 1
    addlo   r0, r0, #32
    blo     1b
    mov     r0, #0
    mcr     p15, 0, r0, c7, c10, 4
    bx      lr

    .section .rodata.pro2vwii, "a"
    .balign 4
    .global driver_seg0, driver_seg0_end
driver_seg0:
    .incbin "seg0.lzma"
driver_seg0_end:
    .balign 4
    .global driver_seg1, driver_seg1_end
driver_seg1:
    .incbin "seg1.bin"
driver_seg1_end:

.ifndef C2W_VC
    .section .bss.pro2vwii, "aw", %nobits
    .balign 8
    .space 0x800
pro2_stack_top:
.endif
