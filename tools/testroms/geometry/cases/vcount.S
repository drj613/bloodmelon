@ SPDX-License-Identifier: GPL-3.0-or-later
@ VCOUNT written while the 3D engine has work and a swap waiting, which moves VBlank and
@ with it the swap.

#include "geometry.h"

#ifdef ARM9
    .macro jump to
    poke16 VCOUNT, \to
    .endm

    .macro triangle
    ldr r0, =0x0000F800
    str r0, [r8, #0x94]
    ldr r0, =0x00000800
    str r0, [r8, #0x94]
    ldr r0, =0x08000000
    str r0, [r8, #0x94]
    .endm

main9:
    start
    draw_scene
    triangle
    gx 0x50, 0
    line 10
    jump 180                        @ on to VBlank
    stat
    line 193
    ldr r0, [r8, #COUNTS]
    stat
    triangle
    gx 0x50, 0
    line 200
    jump 100                        @ a second visible part in this frame
    line 150
    stat
    triangle
    line 189
    jump 50
    stat
    line 100
    stat
    line 192
    ldr r0, [r8, #COUNTS]
    stat
    triangle
    gx 0x50, 0
    line 20
    jump 20
    jump 262
    line 30
    ldr r0, [r8, #COUNTS]
    idle
    bl results
    finish
    .ltorg
    geometry_routines
#else
    only_arm9
#endif
