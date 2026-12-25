@ SPDX-License-Identifier: GPL-3.0-or-later
@ More polygons than polygon RAM holds, then more vertices than vertex RAM holds, each
@ followed by SWAP_BUFFERS, and the overflow flag of DISP3DCNT.

#include "geometry.h"

#define SWAP            0x140
#define BEGIN           0x100
#define VTX_XY          0x94
#define ATTR            0xA4
#define TRIANGLES       0
#define QUADS           1
#define TRIANGLE_STRIP  2
#define OPAQUE          0x001F00C0
#define DISP3DCNT       IO + 0x60

#ifdef ARM9
    .macro polygons primitive, count, attr
    ldr r0, =\attr
    str r0, [r8, #ATTR]
    mov r0, #\primitive
    str r0, [r8, #BEGIN]
    ldr r4, =\count
    bl vertices
    ldr r0, [r8, #COUNTS]
    .endm

    .macro swap mode
    mov r0, #\mode
    str r0, [r8, #SWAP]
    stat
    .endm

    @ reads and clears the flag of a RAM that overflowed
    .macro overflow
    ldr r12, =DISP3DCNT
    ldrh r0, [r12]
    ldr r0, =0x2009
    strh r0, [r12]
    ldrh r0, [r12]
    .endm

main9:
    start
    draw_scene
    idle
    polygons TRIANGLE_STRIP, 2100, OPAQUE
    swap 0
    idle
    ldr r0, [r8, #COUNTS]
    overflow
    polygons QUADS, 6600, OPAQUE    @ waits for VBlank
    idle
    ldr r0, [r8, #COUNTS]
    overflow
    swap 0
    polygons TRIANGLES, 6, OPAQUE
    idle
    ldr r0, [r8, #COUNTS]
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
