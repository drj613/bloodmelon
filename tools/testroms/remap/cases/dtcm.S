@ SPDX-License-Identifier: GPL-3.0-or-later
@ Moves, resizes and disables the DTCM under data, under the stack and over the running
@ code, with the same addresses read just before and just after each change.
#include "common.h"

#ifdef ARM9
    .macro dtcm setting
    ldr r0, =\setting
    DTCM(r0)
    .endm

    .macro control bits
    ldr r0, =\bits
    CONTROL(r0)
    .endm

main9:
    @ main RAM under the four places the DTCM will visit
    dtcm VICTIM + 0x20000 + 0x0A
    poke VICTIM, 0x11110000
    poke VICTIM + 4, 0x11110004
    poke VICTIM + 0x1000, 0x11111000
    poke VICTIM + 0x2000, 0x11112000
    poke VICTIM + 0x4000, 0x22224000
    poke VICTIM + 0x4FF8, 0x2222FFF8

    @ DTCM 16 KB over VICTIM: read twice so the page is cached, then move it
    dtcm VICTIM + 0x0A
    poke VICTIM, 0xDDDD0000
    poke VICTIM + 4, 0xDDDD0004
    holds VICTIM, 0xDDDD0000
    holds VICTIM, 0xDDDD0000
    holds VICTIM + 4, 0xDDDD0004
    dtcm VICTIM + 0x4000 + 0x0A
    holds VICTIM, 0x11110000            @ old place is main RAM again
    holds VICTIM + 4, 0x11110004
    holds VICTIM + 0x4000, 0xDDDD0000   @ new place shows the DTCM
    poke VICTIM, 0x33330000             @ writes follow too
    poke VICTIM + 0x4004, 0x44440004
    dtcm VICTIM + 0x0A
    holds VICTIM, 0xDDDD0000
    holds VICTIM + 4, 0x44440004
    holds VICTIM + 0x4000, 0x22224000

    @ resize: 4 KB, then 32 KB (the 16 KB repeat), then 512 bytes (taken as 4 KB)
    poke VICTIM + 0x1000, 0xDDDD1000    @ DTCM offset 0x1000
    holds VICTIM + 0x1000, 0xDDDD1000
    dtcm VICTIM + 0x06
    holds VICTIM + 0x1000, 0x11111000
    holds VICTIM, 0xDDDD0000
    dtcm VICTIM + 0x0C
    holds VICTIM + 0x1000, 0xDDDD1000
    holds VICTIM + 0x4000, 0xDDDD0000
    dtcm VICTIM + 0x00
    holds VICTIM + 0x1000, 0x11111000
    holds VICTIM, 0xDDDD0000

    @ a base that is not a multiple of the size is rounded down
    dtcm VICTIM + 0x1000 + 0x0A
    holds VICTIM, 0xDDDD0000
    holds VICTIM + 0x1000, 0xDDDD1000

    @ off and on again
    control CTRL_BASE - CTRL_DTCM
    holds VICTIM, 0x33330000
    poke VICTIM, 0x55550000
    control CTRL_BASE
    holds VICTIM, 0xDDDD0000

    @ block transfers across the end of the DTCM and across the end of a move
    poke VICTIM + 0x3FF8, 0xDDDD3FF8
    poke VICTIM + 0x3FFC, 0xDDDD3FFC
    ldr r8, =VICTIM + 0x3FF8
    ldmia r8, {r1-r4}
    tell r1
    tell r2
    tell r3
    tell r4
    expect r2, 0xDDDD3FFC
    expect r3, 0x22224000
    ldr r8, =VICTIM + 0x4FF0            @ outside
    ldmia r8, {r1-r3}
    dtcm VICTIM + 0x4000 + 0x0A
    ldmia r8, {r1-r3}
    tell r3
    expect r3, 0                        @ DTCM offset 0xFF8 was never written
    b stack

    .ltorg

stack:
    @ the stack in the DTCM, moved away between a push and its pop
    dtcm DTCM_HOME + 0x0A
    mov r8, sp
    ldr sp, =DTCM_HOME + 0x1000
    mov r1, #0x61
    mov r2, #0x62
    mov r3, #0x63
    push {r1-r3}
    push {r1-r3}
    pop {r4-r6}
    dtcm VICTIM + 0x20000 + 0x0A
    ldr r4, [sp]                        @ main RAM under the old place
    tell r4
    expect r4, 0
    push {r1-r3}                        @ these go to main RAM
    pop {r4-r6}
    expect r6, 0x63
    dtcm DTCM_HOME + 0x0A
    pop {r4-r6}
    tell r4
    expect r4, 0x61
    mov sp, r8

    @ the DTCM over the running code: fetches ignore it, data reads do not
    ldr r1, =0x02000000 + 0x0A
    ldr r2, =DTCM_HOME + 0x0A
    ldr r3, =here
    ldr r6, =here_end
    ldr r4, [r3]                        @ the instruction word, from main RAM
    DTCM(r1)
here:
    ldr r5, [r3]                        @ DTCM, never written at this offset
    mov r7, #7
    tell r7
    tell r5
    str r7, [r3]
    ldr r5, [r3]
    tell r5
    DTCM(r2)
    ldr r5, [r3]
    cmp r4, r5                          @ main RAM kept the instruction
    movne r7, #0
here_end:
    expect r7, 7
    done
#else
main7:
    done
#endif
