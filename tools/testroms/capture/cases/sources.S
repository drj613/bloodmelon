@ SPDX-License-Identifier: GPL-3.0-or-later
@ Each capture mode with both sources A, both sources B and both kinds of BG0. In a frame
@ the read offset goes through its four values, and each display mode has a quarter of the
@ frames. The 3D layer is scrolled.
@ frames: 40

#include "capture.h"

#ifdef ARM9
main9:
    start_captures
    start_3d
    fill_random FIFO_PIXELS, 0x6000, 0x0D15EA5E
    to_line 192
    mov r7, #0
    picture picture_1, r7
1:  to_line 192
    mov r0, r7, lsl #30             @ the mode is bits 0 and 1 of r7
    mov r4, r0, lsr #1
    tst r7, #4
    orrne r4, r4, #FROM_3D
    tst r7, #8
    orrne r4, r4, #FROM_FIFO
    ldr r0, =WHOLE | BANK(3) | 11 << 8 | 7
    orr r4, r4, r0
    ldr r5, =(SCENE_DISPCNT & ~0x30000) | VRAM_BLOCK(2)
    tst r7, #16
    orrne r5, r5, #BG0_IS_3D
    eor r0, r7, r7, lsr #2          @ the display mode
    eor r0, r0, r7, lsr #4
    and r0, r0, #3
    orr r5, r5, r0, lsl #16
    store IO, r5
    store CAPCNT, r4
    mov r0, r7, lsl #1
    store IO + 0x10, r0
    tst r7, #8                      @ the FIFO is source B or what the screen shows
    andeq r0, r5, #0x30000
    cmpeq r0, #0x30000
    bne 2f
    feed_fifo
2:
    to_line 48
    orr r0, r4, #1 << 26
    store CAPCNT, r0
    to_line 96
    orr r0, r4, #2 << 26
    store CAPCNT, r0
    to_line 144
    orr r0, r4, #3 << 26
    store CAPCNT, r0
    add r7, r7, #1
    cmp r7, #32
    blt 1b
    to_line 192
    finish
    fill_code
    pictures
#else
main7:
    done
#endif
