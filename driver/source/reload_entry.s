@ called by the kernel right before it jumps into the next ios
@ r6 = image, replaces the call that turns the mmu off

    .arm
    .section .text.pro2vwii_reload, "ax"
    .global pro2vwii_reload
    .type pro2vwii_reload, %function
pro2vwii_reload:
    @ cache is flushed already, no writes before it's off
    mov     r7, lr
    mrc     p15, 0, r0, c1, c0, 0
    bic     r0, r0, #5
    mcr     p15, 0, r0, c1, c0, 0
    mov     r9, sp
    @ unused end of our code pages
    ldr     sp, =DRIVER_DATA
    mov     r0, r6
    bl      reload_image
    mov     sp, r9
    bx      r7
    .ltorg
