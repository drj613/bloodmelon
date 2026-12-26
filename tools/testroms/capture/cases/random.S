@ SPDX-License-Identifier: GPL-3.0-or-later
@ Two random writes in every HBlank, each to one of the registers that a captured line
@ depends on or that must not touch it: DISPCAPCNT, DISPCNT, the power of the engines and
@ screens, the banks, sprites, mosaic, scrolling and master brightness.
@ frames: 34

#include "capture.h"

#ifdef ARM9
main9:
    start_captures
    start_3d
    fill_random FIFO_PIXELS, 0x6000, 0x0D15EA5E
    ldr r5, =0x1D872B41
    mov r7, #0
    to_line 192
    poke16 DISPSTAT, 0x18
    poke IRQS + 0x10, IRQ_HBLANK | IRQ_VBLANK
1:  wake
    tst r2, #IRQ_VBLANK
    bne 3f
    mov r4, #2
2:  bl next
    ldr r12, =registers
    mov r0, r5, lsr #28
    add r0, r0, r0, lsl #1
    add r12, r12, r0, lsl #2
    ldmia r12, {r1-r3}              @ address, random bits, fixed bits
    bl next
    and r0, r5, r2
    orr r0, r0, r3
    str r0, [r1]
    subs r4, r4, #1
    bne 2b
    b 1b
3:  add r7, r7, #1
    cmp r7, #28
    beq 5f
    tst r7, #3                      @ the display FIFO is fed in one frame of four
    bne 4f
    feed_fifo
4:  tst r7, #1
    bne 1b
    mov r4, r7, lsl #5
    tst r7, #2
    beq 6f
    picture picture_1, r4
    b 1b
6:  picture picture_2, r4
    b 1b
5:  finish

next:
    eor r5, r5, r5, lsl #13
    eor r5, r5, r5, lsr #17
    eor r5, r5, r5, lsl #5
    bx lr

registers:
    .word CAPCNT, 0x7FFFFFFF, ENABLE
    .word IO + 0x6C, 0xC01F, 0
    .word CAPCNT, 0x7FCFFFFF, WHOLE
    .word CAPCNT, 0x7FCFFFFF, WHOLE
    .word CAPCNT, 0x7FFFFFFF, 0
    .word IO, 0x000F1F08, SCENE_DISPCNT & ~0x000F1F08
    .word IO, 0x000F1F08, SCENE_DISPCNT & ~0x000F1F08
    .word IO, 0x000F0080, SCENE_DISPCNT & ~0x000F0080
    .word POWCNT1, 0x00008203, 0x0000000C
    .word POWCNT1, 0x00008001, 0x0000020E
    .word VRAMCNT_A, 0x1F1F1F1F, 0x80808080
    .word VRAMCNT_A, 0x00000300, 0x80808081
    .word OAM_A + 0x08, 0xC1FFFFFF, 0
    .word OAM_A + 0x20, 0xC1FFFFFF, 0
    .word IO + 0x4C, 0xFFFF, 0
    .word IO + 0x10, 0x01FF01FF, 0
    fill_code
    pictures
#else
main7:
    done
#endif
