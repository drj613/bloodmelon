@ SPDX-License-Identifier: GPL-3.0-or-later
@ The port that takes packed commands. First every word of four slots, each empty, without
@ parameters, with one or with three, so parameters split over words every way. Then words
@ with more parameters, writes to single ports between them and after them, and writes the
@ ports do not take.

#include "geometry.h"

#ifdef ARM9
main9:
    start
    draw_scene
    idle
    mov r4, #0                      @ two bits of r4 a slot
1:  mov r5, #0                      @ the command word
    mov r6, #0                      @ its parameters
    mov r7, #0
2:  mov r0, r7, lsl #1
    mov r0, r4, lsr r0
    and r0, r0, #3
    adr r1, slot_command
    ldrb r2, [r1, r0]
    mov r3, r7, lsl #3
    orr r5, r5, r2, lsl r3
    adr r1, slot_params
    ldrb r2, [r1, r0]
    add r6, r6, r2
    add r7, r7, #1
    cmp r7, #4
    blt 2b
    str r5, [r8]
    stat
    mov r7, #0
3:  cmp r7, r6
    bge 4f
    add r0, r4, r7, lsl #6          @ a different value each
    str r0, [r8]
    add r7, r7, #1
    b 3b
4:  stat
    time
    and r0, r4, #7
    cmp r0, #7
    bne 5f
    idle
    bl results
5:  add r4, r4, #1
    cmp r4, #256
    blt 1b

    ldr r2, =long_words
6:  ldr r0, [r2], #4                @ a command word
    cmn r0, #1
    beq 8f
    str r0, [r8]
    stat
    ldr r5, [r2], #4                @ its parameters, each the last one plus 0x41
    mov r6, #0x100
7:  cmp r5, #0
    strne r6, [r8]
    addne r6, r6, #0x41
    subne r5, r5, #1
    bne 7b
    stat
    idle
    bl results
    b 6b

    @ a single port written while the packed port still waits for parameters
8:  ldr r0, =0x00001C1C             @ two translations
    str r0, [r8]
    mov r0, #0x80
    str r0, [r8]
    str r0, [r8, #0x15 * 4]
    str r0, [r8]
    str r0, [r8, #0x1B * 4]
    str r0, [r8]
    str r0, [r8]
    str r0, [r8, #0x1B * 4]
    str r0, [r8]
    str r0, [r8]
    str r0, [r8]
    str r0, [r8, #0x1B * 4]
    str r0, [r8, #0x1B * 4]
    idle
    bl results

    @ a command of 16 parameters cut short: the next command with several counts them too
    mov r0, #0x1000
    mov r1, #6
9:  str r0, [r8, #0x16 * 4]
    subs r1, r1, #1
    bne 9b
    str r0, [r8, #0x70 * 4]
    stat
    idle
    bl results
    mov r1, #5
10: str r0, [r8, #0x19 * 4]
    subs r1, r1, #1
    bne 10b
    str r0, [r8, #0x71 * 4]
    stat
    idle
    bl results
    str r0, [r8, #0x70 * 4]
    str r0, [r8, #0x70 * 4]
    str r0, [r8, #0x70 * 4]
    idle
    bl results

    @ 8 and 16 bit writes and the words beside the ports queue nothing
    mov r0, #0x15
    strb r0, [r8]
    strh r0, [r8, #2]
    strb r0, [r8, #0x15 * 4]
    strh r0, [r8, #0x11 * 4]
    str r0, [r8, #0x1CC]
    str r0, [r8, #0x1FC]
    str r0, [r8, #0x3C]             @ the last word of the packed port
    str r0, [r8, #0x74]             @ the number 0x1D has a port and no command
    stat
    idle
    bl results

    @ a block write over the packed port
    ldr r2, =0x00001511             @ a push and an identity
    ldr r3, =0x1C151515
    mov r4, #0x40
    mov r5, #0x80
    mov r6, #0xC0
    ldr r7, =0x00150012             @ a pop and, after an empty slot, an identity
    mov r10, #1
    stmia r8, {r2-r7, r10}
    stat
    idle
    bl results
    finish
    .ltorg
slot_command:
    .byte 0x00, 0x15, 0x20, 0x1C
slot_params:
    .byte 0, 0, 1, 3
long_words:
    .word 0x00231615, 18            @ identity, 4 by 4, a vertex of two words
    .word 0x23341617, 62
    .word 0x0000000F, 0             @ numbers without a command
    .word 0xFF151515, 0
    .word 0x41401010, 3
    .word 0x15000010, 1
    .word 0x1C000000, 3
    .word 0x00000000, 0
    .word 0x70717272, 7             @ tests
    .word 0x00001150, 1             @ a swap, then a push that waits for VBlank
    END_LIST
    geometry_routines
#else
    only_arm9
#endif
