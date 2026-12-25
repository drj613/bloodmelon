@ SPDX-License-Identifier: GPL-3.0-or-later
@ Box, position and vector tests, several queued at once and between matrix commands: GXSTAT
@ and the result registers while they are busy and after.

#include "geometry.h"

#ifdef ARM9
main9:
    start
    draw_scene
    ldr r2, =matrices
    ldr r3, =nothing
    bl run_list
    idle
    ldr r2, =tests
    ldr r3, =poll
    bl run_list
    ldr r2, =queued
    ldr r3, =nothing
    bl run_list
    mov r4, #60
1:  add r0, r8, #STAT               @ GXSTAT by the narrower widths catches the engine up too
    ldrb r1, [r0]
    ldrb r1, [r0, #3]
    ldrh r1, [r0]
    ldrh r1, [r0, #2]
    stat
    ldr r1, [r8, #POS_RESULT]
    add r0, r8, #VEC_RESULT
    ldrh r1, [r0]
    time
    subs r4, r4, #1
    bne 1b
    idle
    bl results
    gx 0x50, 0                      @ a test while the engine is frozen
    gx 0x70, 0x00000000
    gx 0x70, 0x00000000
    gx 0x70, 0x08000800
    stat
    idle
    bl results
    line 200
    idle
    bl results
    finish
    .ltorg

    @ reads right after a test's command and again once it is done
poll:
    push {lr}
    stat
    ldr r0, [r8, #POS_RESULT]
    stat
    time
    stat
    time
    idle
    bl results
    pop {pc}

matrices:
    .word 0x10, 1, 0                @ a perspective projection
    .word 0x16, 16, 0x1800, 0, 0, 0, 0, 0x2000, 0, 0, 0, 0, 0xFFFFEFFF, 0xFFFFF000, 0, 0, 0xFFFFE000, 0
    .word 0x10, 1, 2
    .word 0x1C, 3, 0, 0, 0xFFFFD000
    .word 0x1B, 3, 0x0800, 0x0C00, 0x1400
    END_LIST
tests:
    .word 0x70, 3, 0xF800F800, 0x1000F800, 0x10001000      @ around the view
    .word 0x70, 3, 0x70007000, 0x02007000, 0x02000200      @ outside it
    .word 0x70, 3, 0x00000000, 0x08000000, 0x40000400      @ across its edge
    .word 0x70, 3, 0, 0, 0                                 @ flat
    .word 0x71, 2, 0x02000200, 0x0200
    .word 0x71, 2, 0x7FFF8000, 0x8000
    .word 0x72, 1, 0x1FF00000
    .word 0x72, 1, 0x200801FF
    END_LIST
queued:
    .word 0x70, 3, 0, 0x10000000, 0x10001000
    .word 0x70, 3, 0x70007000, 0x02007000, 0x02000200
    .word 0x70, 3, 0xF800F800, 0x1000F800, 0x10001000
    .word 0x11, 1, 0
    .word 0x70, 3, 0, 0, 0
    .word 0x71, 2, 0x01000100, 0
    .word 0x72, 1, 0x1FF00000
    .word 0x12, 1, 1
    .word 0x71, 2, 0x02000200, 0x0200
    .word 0x72, 1, 0x200801FF
    .word 0x70, 3, 0xF800F800, 0x1000F800, 0x10001000
    END_LIST
    geometry_routines
#else
    only_arm9
#endif
