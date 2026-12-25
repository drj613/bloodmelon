@ SPDX-License-Identifier: GPL-3.0-or-later
@ Every command of the geometry engine through its own port, from an idle engine and then
@ each straight after a vertex, when the pipelines are busy. GXSTAT is read while each one
@ works, the timer gives its time and every result register is read after it.

#include "geometry.h"

#ifdef ARM9
main9:
    start
    poke16 IO + 0x60, 0x0009        @ textures and antialiasing
    ldr r2, =setup
    ldr r3, =nothing
    bl run_list
    idle
    bl results
    ldr r2, =commands
    ldr r3, =measure
    bl run_list
    ldr r2, =after_vertex
    ldr r3, =nothing
    bl run_list
    idle
    bl results
    gx 0x50, 0                      @ and the engine stops for VBlank
    stat
    time
    idle
    bl results
    finish
    .ltorg
    geometry_routines

@ projection, position and vector matrices, a viewport, a light and a material
setup:
    .word 0x10, 1, 0
    .word 0x15, 1, 0
    .word 0x1B, 3, 0x0800, 0x0C00, 0x0400
    .word 0x10, 1, 3
    .word 0x15, 1, 0
    .word 0x10, 1, 2
    .word 0x15, 1, 0
    .word 0x60, 1, 0xBFFF0000
    .word 0x29, 1, 0x001F00CF       @ four lights, both faces, opaque
    .word 0x2A, 1, 0
    .word 0x2B, 1, 0
    .word 0x30, 1, 0x7FFF801F
    .word 0x31, 1, 0x03E07C00
    .word 0x32, 1, 0x20000000
    .word 0x32, 1, 0x50100200
    .word 0x33, 1, 0x00007FFF
    .word 0x33, 1, 0x400003FF
    END_LIST

commands:
    .word 0x00, 1, 0
    .word 0x10, 1, 2
    .word 0x11, 1, 0
    .word 0x1C, 3, 0x0100, 0x0200, 0x0300
    .word 0x12, 1, 1
    .word 0x13, 1, 5
    .word 0x14, 1, 5
    .word 0x15, 1, 0
    .word 0x16, 16, 0x1000, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0, 0x1000, 0, 0x10, 0x20, 0x30, 0x1000
    .word 0x17, 12, 0x1000, 0x40, 0, 0, 0x1000, 0, 0, 0, 0x1000, 0x80, 0x90, 0
    .word 0x18, 16, 0x0800, 0, 0, 0, 0, 0x1800, 0, 0, 0, 0, 0x1000, 0, 0x100, 0, 0, 0x1000
    .word 0x19, 12, 0x1000, 0, 0x100, 0, 0x1000, 0, 0, 0, 0x1000, 1, 2, 3
    .word 0x1A, 9, 0x0FFF, 1, 2, 3, 0x1001, 4, 5, 6, 0x0FFD
    .word 0x1B, 3, 0x0F00, 0x1100, 0x1000
    .word 0x1C, 3, 0xFFFFFF00, 0x0010, 0x0020
    .word 0x10, 1, 0
    .word 0x18, 16, 0x1000, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0, 0x1000, 0, 0x20, 0, 0, 0x1000
    .word 0x10, 1, 1
    .word 0x1C, 3, 0x40, 0x40, 0x40
    .word 0x10, 1, 3
    .word 0x1C, 3, 0x200, 0x100, 0
    .word 0x10, 1, 2
    .word 0x1D, 1, 1                @ three numbers without a command
    .word 0x1E, 1, 2
    .word 0x1F, 1, 3
    .word 0x20, 1, 0x7C1F
    .word 0x21, 1, 0x1FF00000
    .word 0x22, 1, 0x00400040
    .word 0x40, 1, 0                @ triangles
    .word 0x23, 2, 0x01000100, 0x0000
    .word 0x24, 1, 0x00040300
    .word 0x25, 1, 0x02000000
    .word 0x26, 1, 0x00100100
    .word 0x27, 1, 0x00100100
    .word 0x28, 1, 0x00300C03
    .word 0x29, 1, 0x001F00CF
    .word 0x2A, 1, 0x40000000
    .word 0x2B, 1, 0x1234
    .word 0x30, 1, 0x001F7C00
    .word 0x31, 1, 0x80008000
    .word 0x32, 1, 0x9FF001FF
    .word 0x33, 1, 0xC0007C1F
    .word 0x34, 32, 0x03020100, 0x07060504, 0x0B0A0908, 0x0F0E0D0C, 0x13121110, 0x17161514, 0x1B1A1918, 0x1F1E1D1C, 0x23222120, 0x27262524, 0x2B2A2928, 0x2F2E2D2C, 0x33323130, 0x37363534, 0x3B3A3938, 0x3F3E3D3C, 0x43424140, 0x47464544, 0x4B4A4948, 0x4F4E4D4C, 0x53525150, 0x57565554, 0x5B5A5958, 0x5F5E5D5C, 0x63626160, 0x67666564, 0x6B6A6968, 0x6F6E6D6C, 0x73727170, 0x77767574, 0x7B7A7978, 0xFF7E7D7C
    .word 0x21, 1, 0x1FF00000       @ lit with the shininess table
    .word 0x41, 1, 0
    .word 0x60, 1, 0xBF7F1010
    .word 0x70, 3, 0xF800F800, 0x1000F800, 0x10001000
    .word 0x71, 2, 0x02000200, 0x0200
    .word 0x72, 1, 0x1FF00000
    .word 0x10, 1, 0
    END_LIST

@ each command behind a vertex that completes a triangle, so it waits on the pipelines
after_vertex:
    .word 0x10, 1, 2
    .word 0x40, 1, 0
#define VERTEX    .word 0x25, 1, 0x01000080; .word 0x25, 1, 0x00800100; .word 0x25, 1, 0xFF80FF80
#define BEHIND(command, count, ...) VERTEX; .word command, count, __VA_ARGS__
    BEHIND(0x00, 1, 0)
    BEHIND(0x10, 1, 2)
    BEHIND(0x11, 1, 0)
    BEHIND(0x12, 1, 1)
    BEHIND(0x13, 1, 2)
    BEHIND(0x14, 1, 2)
    BEHIND(0x15, 1, 0)
    BEHIND(0x16, 16, 0x1000, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0, 0x1000)
    BEHIND(0x17, 12, 0x1000, 0, 0, 0, 0x1000, 0, 0, 0, 0x1000, 0, 0, 0)
    BEHIND(0x18, 16, 0x1000, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0, 0x1000)
    BEHIND(0x19, 12, 0x1000, 0, 0, 0, 0x1000, 0, 0, 0, 0x1000, 0, 0, 0)
    BEHIND(0x1A, 9, 0x1000, 0, 0, 0, 0x1000, 0, 0, 0, 0x1000)
    BEHIND(0x1B, 3, 0x1000, 0x1000, 0x1000)
    BEHIND(0x1C, 3, 1, 1, 1)
    BEHIND(0x20, 1, 0x001F)
    BEHIND(0x21, 1, 0x1FF00000)
    BEHIND(0x22, 1, 0x00100010)
    BEHIND(0x23, 2, 0x00800080, 0)
    BEHIND(0x29, 1, 0x001F00C0)
    BEHIND(0x2A, 1, 0)
    BEHIND(0x2B, 1, 0)
    BEHIND(0x30, 1, 0x7FFF801F)
    BEHIND(0x31, 1, 0x03E07C00)
    BEHIND(0x32, 1, 0x20000000)
    BEHIND(0x33, 1, 0x00007FFF)
    BEHIND(0x34, 32, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32)
    BEHIND(0x40, 1, 1)              @ quads, then strips of both
    VERTEX
    VERTEX
    BEHIND(0x40, 1, 2)
    VERTEX
    VERTEX
    BEHIND(0x40, 1, 3)
    VERTEX
    VERTEX
    BEHIND(0x41, 1, 0)
    BEHIND(0x60, 1, 0xBFFF0000)
    BEHIND(0x70, 3, 0, 0x10000000, 0x10001000)
    BEHIND(0x71, 2, 0x01000100, 0)
    BEHIND(0x72, 1, 0)
    END_LIST
#else
    only_arm9
#endif
