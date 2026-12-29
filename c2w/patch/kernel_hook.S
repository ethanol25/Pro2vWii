@ runs inside the wii ios at 0x13a7c000, after every module load
@ r7 = module header
@ relative branches only

.include "pro2vwii_cfg.inc"
.syntax unified
.arm

.section .rodata.khook, "a"
.balign 4
.global kernel_hook_start
.ifdef C2W_VC
@ vc is one image, patched directly
kernel_hook_start:
.global kernel_hook_end
kernel_hook_end:
.else

.equ OH1_ENTRY,             0x138b0000
.equ OH1_BOOTSTRAP_CALL,    0x138b2378
.equ OH1_RECV_WRAPPER1,     0x138b365c
.equ OH1_RECV_WRAPPER2,     0x138b366c
.equ OH1_REPLY_WRAPPER1,    0x138b36f4
.equ OH1_REPLY_WRAPPER2,    0x138b3704
.equ WRAPPER_SIGNATURE1,    0x4778
.equ WRAPPER_SIGNATURE2,    0xbd00

.equ ORIGINAL_BOOTSTRAP_BL, 0xf001f9cc
.equ PATCHED_BOOTSTRAP_BL,  PRO2_BOOTSTRAP_BL
.equ ABS_THUMB_JUMP,        0x4b004718
.equ RECV_HOOK,             PRO2_RECV_HOOK_THUMB
.equ REPLY_HOOK,            PRO2_REPLY_HOOK_THUMB

kernel_hook_start:
    stmdb sp!, {r0-r3, r12, lr}
    b 1f
    @ nintendo's own call, driver/source/reload.c changes it
next_call:
    .word 0xffff24a8
1:

    ldr r0, [r7, #24]
    ldr r1, =OH1_ENTRY
    cmp r0, r1
    bne 9f

    @ unknown or already patched
    ldr r0, =OH1_BOOTSTRAP_CALL
    ldr r1, [r0]
    ldr r2, =ORIGINAL_BOOTSTRAP_BL
    cmp r1, r2
    bne 9f

    @ two known builds
    ldr r0, =OH1_RECV_WRAPPER1
    ldrh r1, [r0]
    ldr r2, =WRAPPER_SIGNATURE1
    cmp r1, r2
    beq 1f
    ldr r2, =WRAPPER_SIGNATURE2
    cmp r1, r2
    bne 9f
    ldr r0, =OH1_RECV_WRAPPER2
    ldr r12, =OH1_REPLY_WRAPPER2
    b 2f
1:
    ldr r12, =OH1_REPLY_WRAPPER1
2:
    @ ReceiveMessage and ResourceReply
    ldr r1, =ABS_THUMB_JUMP
    str r1, [r0]
    ldr r1, =RECV_HOOK
    str r1, [r0, #4]
    bl cache_code_line

    mov r0, r12
    ldr r1, =ABS_THUMB_JUMP
    str r1, [r0]
    ldr r1, =REPLY_HOOK
    str r1, [r0, #4]
    bl cache_code_line

    @ resource manager registration call
    ldr r0, =OH1_BOOTSTRAP_CALL
    ldr r1, =PATCHED_BOOTSTRAP_BL
    str r1, [r0]
    bl cache_code_line

9:
    ldmia sp!, {r0-r3, r12, lr}
    ldr r12, next_call
    bx r12

cache_code_line:
    mcr p15, 0, r0, c7, c10, 1
    add r3, r0, #4              @ second word can sit in the next line
    mcr p15, 0, r3, c7, c10, 1
    mcr p15, 0, r3, c7, c5, 1
    mov r3, #0
    mcr p15, 0, r3, c7, c10, 4
    mcr p15, 0, r0, c7, c5, 1
    bx lr

.ltorg
.global kernel_hook_end
kernel_hook_end:
.endif
