@ SPDX-License-Identifier: GPL-3.0-or-later
@ The engine frozen by SWAP_BUFFERS late in the frame and then flooded, so that each frame
@ ends with a full FIFO, a full stall queue and the CPU stalled: what a savestate made at
@ a frame boundary holds.

#include "geometry.h"

#ifdef ARM9
    @ eleven words of up to four commands each
    .macro burst
    stmia r8, {r1-r7, r9-r11, lr}
    .endm

main9:
    start
    draw_scene
    idle
    .rept 2
    line 200
    mov r0, #0
    str r0, [r8, #0x140]
    ldr r1, =0x11151515
    ldr r2, =0x12151515
    mov r3, #1
    ldr r4, =0x15111515
    ldr r5, =0x00151515
    mov r6, r4
    mov r7, r5
    ldr r10, =0x15151511
    mov lr, #0x15
    mov r9, r1
    mov r11, r4
    @ a box test half written, so that the parameter counts are part way
    str r3, [r8, #0x70 * 4]
    .rept 10
    burst
    .endr
    ldr r9, =FLAGS
    ldr r11, =0x05000000
    stat
    time
    peek16 VCOUNT
    idle
    bl results
    .endr
    finish
    .ltorg
    geometry_routines
#else
    only_arm9
#endif
