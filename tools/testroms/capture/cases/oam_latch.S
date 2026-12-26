@ SPDX-License-Identifier: GPL-3.0-or-later
@ Move one sprite after the 2D engine has prepared it for the current row.
@ frames: 5

#include "capture.h"

#ifdef ARM9
main9:
    irqs IRQ_VCOUNT
    set16 POWCNT1, ALL_ON
    set8 VRAMCNT_A + 1, 0x82          @ B holds the tiles for engine A's objects
    set8 VRAMCNT_A + 2, 0x80          @ capture into C
    set16 PALETTES, 0x001f
    set16 PALETTES + 0x202, 0x03e0
    ldr r1, =VRAM_A_OBJ
    ldr r0, =0x11111111
    .rept 8
    str r0, [r1], #4
    .endr
    ldr r1, =OAM_A
    mov r0, #0x200
    mov r2, #128
1:  str r0, [r1], #8
    subs r2, r2, #1
    bne 1b
    poke OAM_A, (8 << 16) | 48      @ one 8 x 8 object at (8, 48)
    poke OAM_A + 4, 0
    poke IO, 0x00011010
    to_line 192
    poke CAPCNT, WHOLE | BANK(2)
    to_line 48
    set16 OAM_A + 2, 96             @ row 48 still uses x=8, row 49 uses x=96
    to_line 192
    finish
#else
main7:
    done
#endif
