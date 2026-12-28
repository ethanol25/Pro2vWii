@ fills the remote list up to 4 with fake wii remotes
@ runs in mcp right before the list is saved for wii mode
@ r0 = conf, r1 = list: count, 10 * (6 address, 64 name)
.syntax unified
.thumb

.equ memcpy,    0x05059018
.equ memset,    0x05059020
.equ save_list, 0x0503abc4
.equ ENTRY,     70
.equ LIST_MAX,  10
.equ WANTED,    4

    push {r0-r7, lr}
    ldrb r6, [r1]
    cmp r6, #LIST_MAX
    bls 1f
    movs r6, #LIST_MAX
1:
    adds r4, r1, #1             @ from
    movs r5, r4                 @ to
    movs r7, #WANTED            @ missing
    movs r0, #0
    str r0, [sp, #8]            @ new count

next:
    subs r6, #1
    bmi add
    @ our old ones go
    ldrb r0, [r4, #3]
    cmp r0, #0xba
    bne keep
    ldrb r0, [r4, #4]
    cmp r0, #0xed
    bne keep
    ldrb r0, [r4, #5]
    cmp r0, #0xfe
    beq drop
keep:
    movs r0, r5
    movs r1, r4
    movs r2, #ENTRY
    bl memcpy
    ldr r0, [sp, #8]
    adds r0, #1
    str r0, [sp, #8]
    @ RVL-CNT-01, no balance board
    ldrb r0, [r5, #6 + 13]
    cmp r0, #'C'
    bne 2f
    ldrb r0, [r5, #6 + 17]
    cmp r0, #'0'
    bne 2f
    @ -UC and -XB don't count
    ldrb r0, [r5, #6 + 19]
    cmp r0, #'-'
    bne 1f
    ldrb r0, [r5, #6 + 20]
    cmp r0, #'T'
    bne 2f
1:
    subs r7, #1
2:
    adds r5, #ENTRY
drop:
    adds r4, #ENTRY
    b next

add:
    movs r6, #0
1:
    cmp r6, r7
    bge done
    ldr r0, [sp, #8]
    cmp r0, #LIST_MAX
    bge done
    adds r0, #1
    str r0, [sp, #8]
    movs r0, r5
    movs r1, #0
    movs r2, #ENTRY
    bl memset
    movs r0, r5
    adr r1, fake
    movs r2, #6 + 19
    bl memcpy
    ldrb r0, [r5]
    adds r0, r6
    strb r0, [r5]
    adds r5, #ENTRY
    adds r6, #1
    b 1b

done:
    ldr r0, [sp, #8]
    ldr r1, [sp, #4]
    strb r0, [r1]
    pop {r0-r7}
    pop {r3}
    mov lr, r3
    ldr r3, =save_list + 1
    bx r3

.balign 4
fake:
    .byte 0xd0, 0x00, 0xdf, 0xba, 0xed, 0xfe
    .ascii "Nintendo RVL-CNT-01"
.balign 4
.ltorg
