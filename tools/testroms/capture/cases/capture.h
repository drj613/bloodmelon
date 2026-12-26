@ SPDX-License-Identifier: GPL-3.0-or-later
@ What the capture programs share: the 2D engine programs' scene with banks C and D on the
@ LCDC bus, two 3D pictures, the display FIFO's DMA, and waits that halt.
@ r0, r1 and r12 are scratch in every macro here. r8 is the base of the geometry command
@ ports: a command's own port is at r8 + 4 * command.

#include "../../mainloop/cases/mainloop.h"
#include "../../gpu2d/cases/gpu2d.h"
#include "../../gpu2d/cases/scene.h"

#define DISPSTAT     (IO + 4)
#define DISP3DCNT    (IO + 0x60)
#define CAPCNT       (IO + 0x64)                /* DISPCAPCNT */
#define GX           (IO + 0x400)
#define RENDERING_ON 0x0004                     /* a bit of POWCNT1 */

#define ENABLE       (1 << 31)
#define SOURCE_B     (1 << 29)
#define BLEND        (2 << 29)
#define FROM_3D      (1 << 24)                  /* source A: the 3D layer alone */
#define FROM_FIFO    (1 << 25)                  /* source B: the display FIFO */
#define SIZE(n)      ((n) << 20)                /* 128x128, 256x64, 256x128, 256x192 */
#define OFFSET(n)    ((n) << 18)
#define BANK(n)      ((n) << 16)
#define WHOLE        (ENABLE | SIZE(3))
#define EQUAL_PARTS  (BLEND | 8 << 8 | 8)

@ engine A's DISPCNT: BG0 is the 3D layer; the bank source B and display mode 2 read
#define BG0_IS_3D    0x8
#define VRAM_BLOCK(n) ((n) << 18)

#define FIFO_PIXELS  0x02040000                 /* 256 x 192 for the display FIFO */

@ a background of 256x256 pixels of 15 bits, from 16 KiB block n of the engine's VRAM
#define BITMAP(n)    (0x4084 | (n) << 8)

#define OPAQUE       0x001F00C0
#define TRANSLUCENT  0x020C00C0

#ifdef ARM9
    .macro start_captures
    irqs IRQ_VCOUNT
    set_scene
    set8 VRAMCNT_A + 2, 0x80
    set8 VRAMCNT_A + 3, 0x80
    .endm

    @ Halts until line n starts. The match is made as a line starts, so during line n it
    @ waits for the next frame's.
    .macro to_line n
    poke16 DISPSTAT, ((\n & 0xFF) << 8) | ((\n & 0x100) >> 1) | 0x20
    poke IRQS + 0x14, IRQ_VCOUNT
    halt
    .endm

    @ a register of the console takes the value of one of the CPU
    .macro store addr, reg
    ldr r12, =\addr
    str \reg, [r12]
    .endm

    @ the DMA that feeds the display FIFO, until the next VBlank stops it
    .macro feed_fifo
    poke IO + 0xB0, FIFO_PIXELS
    poke IO + 0xB4, IO + 0x68
    poke IO + 0xB8, 0xA6400004
    .endm

    @ background n, 2 or 3, of the engine at base shows its bitmap as it is, from line y on
    .macro upright base, n, y
    poke \base + 0x10 * \n, 0x100
    poke \base + 0x10 * \n + 4, 0x1000000
    poke \base + 0x10 * \n + 8, 0
    poke \base + 0x10 * \n + 12, \y << 8
    .endm

    .macro gx command, value
    ldr r0, =\value
    str r0, [r8, #\command * 4]
    .endm

    @ identity matrices, a viewport of the whole screen, and behind the polygons a colour
    @ that is transparent
    .macro start_3d
    ldr r8, =GX
    poke GX + 0x200, 0x8000
    set16 DISP3DCNT, 0x0019             @ textures, blending, antialiasing
    poke IO + 0x350, 0x3F00294A
    poke IO + 0x354, 0x7FFF
    gx 0x10, 0
    gx 0x15, 0
    gx 0x10, 3
    gx 0x15, 0
    gx 0x10, 2
    gx 0x60, 0xBFFF0000
    .endm

    @ Sends the list at addr, moved to the right by reg. The next VBlank takes it.
    .macro picture addr, reg
    gx 0x15, 0
    str \reg, [r8, #0x1C * 4]
    mov r0, #0
    str r0, [r8, #0x1C * 4]
    str r0, [r8, #0x1C * 4]
    ldr r12, =\addr
9008:
    ldr r0, [r12], #4
    ldr r1, [r12], #4
    str r1, [r8, r0, lsl #2]
    cmp r0, #0x50
    bne 9008b
    .endm

    @ A list is pairs of a command and its parameter, up to SWAP_BUFFERS.
    .macro vertex colour, x, y, z
    .word 0x20, \colour
    .word 0x23, (\x & 0xFFFF) | (\y << 16)
    .word 0x23, \z & 0xFFFF
    .endm

    @ a rectangle with a colour at each corner
    .macro quad attr, x0, y0, x1, y1, z, c0, c1, c2, c3
    .word 0x29, \attr
    .word 0x40, 1
    vertex \c0, \x0, \y0, \z
    vertex \c1, \x0, \y1, \z
    vertex \c2, \x1, \y1, \z
    vertex \c3, \x1, \y0, \z
    .endm

    .macro swap_buffers
    .word 0x50, 0
    .endm

    @ two pictures that share no pixel's colour; put them after the code
    .macro pictures
picture_1:
    .word 0x2A, 0
    quad OPAQUE, -0xB00, -0xA00, 0x900, 0xC00, 0x200, 0x7C1F, 0x03FF, 0x7FE0, 0x001F
    quad TRANSLUCENT, -0x400, -0xE00, 0xE00, 0x300, -0x200, 0x7FFF, 0x2108, 0x7C00, 0x03E0
    swap_buffers
picture_2:
    .word 0x2A, 0
    quad OPAQUE, -0xE00, -0xF00, 0x100, 0xF00, 0x100, 0x0010, 0x4210, 0x0210, 0x4010
    quad OPAQUE, -0x200, -0x500, 0xC00, 0x700, 0x300, 0x4200, 0x0200, 0x4000, 0x56B5
    swap_buffers
    .endm
#endif
