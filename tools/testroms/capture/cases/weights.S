@ SPDX-License-Identifier: GPL-3.0-or-later
@ Every pair of blend weights, those above 16 too, one pair to a line: DISPCAPCNT is written
@ in each HBlank for the line after it. Source B is bank C.
@ frames: 12

#include "capture.h"

#ifdef ARM9
main9:
    start_captures
    poke IO, SCENE_DISPCNT | VRAM_BLOCK(2)
    ldr r6, =CAPCNT
    ldr r7, =WHOLE | BLEND | BANK(3)
    mov r5, #0                      @ EVA in bits 0 to 4 and EVB in 5 to 9
    to_line 192
    poke16 DISPSTAT, 0x10
    poke IRQS + 0x10, IRQ_HBLANK
1:  wake
    and r0, r5, #0x1F
    and r1, r5, #0x3E0
    orr r0, r0, r1, lsl #3
    orr r0, r0, r7
    str r0, [r6]
    ldr r12, =VCOUNT_AT
    ldrh r0, [r12]
    cmp r0, #192
    addlt r5, r5, #1
    ldr r12, =1024 + 192
    cmp r5, r12
    blt 1b
    finish
    fill_code
#else
main7:
    done
#endif
