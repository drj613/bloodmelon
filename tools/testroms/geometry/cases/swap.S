@ SPDX-License-Identifier: GPL-3.0-or-later
@ SWAP_BUFFERS: twice in one frame, with no polygons, with each sorting and depth mode and
@ with translucent polygons between opaque ones.

#include "geometry.h"

#define SWAP            0x140
#define BEGIN           0x100
#define VTX_XY          0x94
#define ATTR            0xA4
#define TRIANGLES       0
#define QUADS           1
#define TRIANGLE_STRIP  2
#define OPAQUE          0x001F00C0
#define TRANSLUCENT     0x000A00C0

#ifdef ARM9
    .macro vblank
    line 191
    line 193
    .endm

    .macro swap mode
    mov r0, #\mode
    str r0, [r8, #SWAP]
    stat
    .endm

    .macro counts
    ldr r0, [r8, #COUNTS]
    .endm

    .macro polygons primitive, count, attr
    ldr r0, =\attr
    str r0, [r8, #ATTR]
    mov r0, #\primitive
    str r0, [r8, #BEGIN]
    ldr r4, =\count
    bl vertices
    counts
    .endm

main9:
    start
    draw_scene
    idle
    polygons TRIANGLES, 15, OPAQUE
    polygons QUADS, 16, TRANSLUCENT
    swap 0
    swap 3                          @ a second in the same frame, with no polygons
    vblank
    stat
    counts
    vblank
    idle
    counts

    polygons TRIANGLES, 12, TRANSLUCENT
    polygons TRIANGLES, 12, OPAQUE
    polygons TRIANGLES, 12, TRANSLUCENT
    swap 1                          @ translucent ones keep their order
    vblank
    idle
    counts
    polygons TRIANGLES, 12, TRANSLUCENT
    polygons QUADS, 8, OPAQUE
    swap 2                          @ depth by w
    stat
    counts
    bl results
    finish
    .ltorg

    @ r4 vertices on a path that keeps every polygon on the screen and facing both ways
vertices:
    mov r5, #0
1:  and r0, r5, #15
    mov r1, r5, lsr #4
    and r1, r1, #15
    mov r0, r0, lsl #8
    sub r0, r0, #0x800
    mov r2, r5, lsl #31
    add r0, r0, r2, lsr #25         @ every other one a little to the side
    mov r1, r1, lsl #8
    sub r1, r1, #0x800
    tst r5, #2
    addne r1, r1, #0x180
    mov r0, r0, lsl #16
    mov r0, r0, lsr #16
    orr r0, r0, r1, lsl #16
    str r0, [r8, #VTX_XY]
    add r5, r5, #1
    cmp r5, r4
    blt 1b
    bx lr
    .ltorg
    geometry_routines
#else
    only_arm9
#endif
