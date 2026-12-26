@ SPDX-License-Identifier: GPL-3.0-or-later
@ Banks that were captured into, seen again as backgrounds and as a texture. The captures
@ start at offset 3, so all but the first 64 lines wrap to the start of the bank, and there
@ the reference marks blocks of the next bank as written. A view that was up to date before
@ the capture goes on with the old pixels, until something else marks them.
@ frames: 14

#include "capture.h"

#define BANK_B       0x06820000                 /* on the LCDC bus */
@ VRAMCNT values: engine A's backgrounds at 0x20000 and 0x40000, the first texture slot
#define B_IS_BG      0x89
#define C_IS_BG      0x91
#define IS_LCDC      0x80
#define IS_TEXTURE   0x83

#define TO_D         (WHOLE | BANK(3))
@ a copy of bank D, read from line 64 * n
#define COPY_OF_D(n) (WHOLE | SOURCE_B | OFFSET(3) | (n) << 26)
#define BITMAPS      0x00010C05                 /* mode 5 with BG2 and BG3 */
@ engine A must not look at its backgrounds while a bank is away
#define BLANK        (0x00010080 | VRAM_BLOCK(3))

#ifdef ARM9
    @ what holds from here to the start of line `until`
    .macro stage b, c, display, control, until=192
    set8 VRAMCNT_A + 1, \b
    set8 VRAMCNT_A + 2, \c
    poke IO, \display
    poke CAPCNT, \control
    to_line \until
    .endm

main9:
    start_captures
    start_3d
    set16 IO + 0x0C, BITMAP(8)          @ bank B
    set16 IO + 0x0E, BITMAP(16) + 1     @ bank C, behind it
    upright IO, 2, 64
    upright IO, 3, 64
    to_line 192

    stage B_IS_BG, C_IS_BG, BITMAPS, TO_D
    stage B_IS_BG, IS_LCDC, BLANK, COPY_OF_D(0) | BANK(2)
    stage IS_LCDC, C_IS_BG, BLANK, COPY_OF_D(1) | BANK(1)   @ marks the first half of C
    stage B_IS_BG, C_IS_BG, BITMAPS, TO_D
    set8 VRAMCNT_A + 1, IS_LCDC
    set16 BANK_B + 0x8010, 0x83E0                           @ marks one line of B
    stage B_IS_BG, C_IS_BG, BITMAPS, TO_D
    pool

    mov r7, #0
    picture textured, r7
    stage IS_TEXTURE, IS_LCDC, BLANK, 0
    to_line 216                                             @ the texture has been read
    stage IS_LCDC, IS_LCDC, BLANK, COPY_OF_D(2) | BANK(1)
    stage IS_TEXTURE, IS_LCDC, BLANK, TO_D | FROM_3D
    set8 VRAMCNT_A + 1, IS_LCDC
    set16 BANK_B + 0xC010, 0xFC1F
    stage IS_TEXTURE, IS_LCDC, BLANK, TO_D | FROM_3D
    finish
    fill_code

    @ the whole screen, with the texture from line 64 on
textured:
    .word 0x2A, 7 << 26 | 5 << 23 | 5 << 20
    .word 0x29, OPAQUE
    .word 0x40, 1
    .word 0x22, 0x04000000
    vertex 0x7FFF, -0x1000, 0x1000, 0
    .word 0x22, 0x10000000
    vertex 0x7FFF, -0x1000, -0x1000, 0
    .word 0x22, 0x10001000
    vertex 0x7FFF, 0x1000, -0x1000, 0
    .word 0x22, 0x04001000
    vertex 0x7FFF, 0x1000, 0x1000, 0
    swap_buffers
#else
main7:
    done
#endif
