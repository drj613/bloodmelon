@ SPDX-License-Identifier: GPL-3.0-or-later
@ VCOUNT written while a frame captures the 3D layer. Lines are left out or captured twice,
@ the layer is blank after the write, and a capture whose frame never counts line 192 goes
@ on in the next. A capture also starts wherever the count is set to 0.
@ frames: 20

#include "capture.h"

#ifdef ARM9
main9:
    start_captures
    start_3d
    poke IO, SCENE_DISPCNT | BG0_IS_3D
    mov r7, #0
    to_line 192
    picture picture_1, r7
    to_line 192
    ldr r6, =jumps
1:  ldr r0, [r6], #4                    @ DISPCAPCNT from VBlank on
    store CAPCNT, r0
    ldr r4, [r6], #4                    @ the line of the write
    ldr r12, =DISPSTAT
    mov r0, r4, lsl #8
    orr r0, r0, #0x20
    strh r0, [r12]
    poke IRQS + 0x14, IRQ_VCOUNT
    halt
    ldr r0, [r6], #4                    @ DISPCAPCNT from there on
    store CAPCNT, r0
    ldr r0, [r6], #4                    @ the next line
    ldr r12, =VCOUNT_AT
    strh r0, [r12]
    to_line 192
    ldr r12, =jumps_end
    cmp r6, r12
    blt 1b
    to_line 192
    finish
    fill_code
    pictures

    .macro jump before, at, after, to
    .word \before, \at, \after, \to
    .endm

#define LAYER_TO_C (WHOLE | FROM_3D | BANK(2))
#define LINE_TO_D  (WHOLE | BANK(3))
jumps:
    jump LAYER_TO_C, 50, LAYER_TO_C, 90
    jump LAYER_TO_C, 60, LAYER_TO_C, 61         @ where the count goes anyway
    jump LINE_TO_D, 120, LINE_TO_D, 40
    jump LINE_TO_D, 100, LINE_TO_D, 200
    jump 0, 30, LAYER_TO_C, 0
    jump LAYER_TO_C, 20, LINE_TO_D, 0
    jump LINE_TO_D, 150, LINE_TO_D, 191
jumps_end:
#else
main7:
    done
#endif
