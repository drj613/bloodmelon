@ SPDX-License-Identifier: GPL-3.0-or-later
@ POWCNT1 turns each half of the 3D engine off and on: in the middle of a command list,
@ across VBlank and around writes to every register. A register takes some widths and not
@ others; DISP3DCNT and the rendering registers are read back or left for VBlank to latch.

#include "geometry.h"

#define GEOMETRY_OFF    0x8207
#define RENDERING_OFF   0x820B
#define BOTH_OFF        0x8203
#define REG             IO + 0x300      /* the rendering registers start at REG + 0x20 */
#define DISP3DCNT       IO + 0x60

#ifdef ARM9
    @ a write of each width; `value` differs from one call to the next
    .macro widths addr, value
    ldr r12, =\addr
    ldr r0, =\value
    str r0, [r12]
    ldr r0, =\value ^ 0x1234
    strh r0, [r12, #2]
    ldr r0, =\value ^ 0x55
    strb r0, [r12, #1]
    .endm

    @ 0x3C0 to 0x3FF holds no register but follows the rendering power
    .macro unused
    widths REG + 0xC0, 0x55AA55AA
    widths REG + 0xFC, 0x33CC33CC
    read32 REG + 0xC0
    read16 REG + 0xC2
    ldr r12, =REG + 0xFC
    ldrb r0, [r12, #3]
    read32 REG + 0xFC
    .endm

    .macro power value
    poke16 POWCNT1, \value
    stat
    .endm

    .macro read16 addr
    ldr r12, =\addr
    ldrh r0, [r12]
    .endm

    .macro read32 addr
    ldr r12, =\addr
    ldr r0, [r12]
    .endm

main9:
    start
    draw_scene
    idle
    ldr r2, =list
    ldr r3, =nothing
    bl run_list
    power GEOMETRY_OFF              @ frozen in mid-list
    stat
    stat
    time
    bl results
    ldr r2, =list                   @ writes are dropped
    ldr r3, =nothing
    bl run_list
    widths REG + 0x110, 0x7FF       @ 0x410, the packed port
    widths REG + 0x310, 0x12        @ 0x610
    stat
    power ALL_ON
    idle
    bl results

    ldr r2, =list
    ldr r3, =nothing
    bl run_list
    power RENDERING_OFF
    widths REG + 0x30, 0x1111
    widths REG + 0x40, 0x1F
    widths REG + 0x50, 0x12345678
    widths REG + 0x60, 0x7F3F1F0F
    widths REG + 0x80, 0x7C1F03E0
    widths DISP3DCNT, 0x3FFF
    unused
    idle
    bl results
    power BOTH_OFF
    idle
    power ALL_ON
    idle
    bl results

    @ every rendering register by every width
    widths DISP3DCNT, 0x7FFF
    widths REG + 0x20, 0x55
    widths REG + 0x30, 0x1234ABCD
    widths REG + 0x34, 0x2345BCDE
    widths REG + 0x38, 0x3456CDEF
    widths REG + 0x3C, 0x4567DEF0
    widths REG + 0x40, 0x0D
    widths REG + 0x50, 0x12345678
    widths REG + 0x54, 0x6FFF7ABC
    widths REG + 0x58, 0x001F4210
    widths REG + 0x5C, 0x7ABC
    widths REG + 0x60, 0xFF817E01
    widths REG + 0x64, 0x10203040
    widths REG + 0x78, 0x50607080
    widths REG + 0x7C, 0x8899AABB
    widths REG + 0x80, 0x001F03E0
    widths REG + 0xBC, 0x7C00FFFF
    unused
    widths REG + 0x310, 0x7FFF
    read16 DISP3DCNT
    read32 DISP3DCNT
    read16 IO + 0x320
    read32 IO + 0x320
    read16 IO + 0x322
    ldr r12, =IO + 0x320
    ldrb r0, [r12]
    line 193                        @ latched at VBlank

    @ then registers changed alone, for the next VBlank
    widths REG + 0x40, 0x10
    widths DISP3DCNT, 0x0004
    widths REG + 0x54, 0x00007FFF
    ldr r0, =0x1FFF
    ldr r12, =REG + 0x5C
    strh r0, [r12]
    widths DISP3DCNT, 0x0F81        @ fog shift and alpha test off
    line 100
    line 193

    @ a swap asked for while the geometry engine is off waits for it
    line 100
    gx 0x50, 0
    stat
    power GEOMETRY_OFF
    line 193
    stat
    line 0
    power ALL_ON
    ldr r2, =list
    ldr r3, =nothing
    bl run_list
    stat
    time
    idle
    bl results
    finish
    .ltorg
list:
    .word 0x10, 1, 2
    .rept 8
    .word 0x18, 16, 0x1000, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0, 0x1000, 0, 0x10, 0x20, 0x30, 0x1000
    .word 0x25, 1, 0x00800080
    .word 0x11, 1, 0
    .word 0x12, 1, 1
    .endr
    .rept 12                        @ work that outlasts the writes
    .word 0x70, 3, 0, 0, 0
    .endr
    END_LIST
    geometry_routines
#else
    only_arm9
#endif
