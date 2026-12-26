@ SPDX-License-Identifier: GPL-3.0-or-later
@ 3D on both screens. Engine A shows the picture on one screen and captures it into bank C
@ or D in turn. Engine B shows the other bank, which holds the last picture, on the other
@ screen. First each frame has its own 3D picture, then every second one.
@ frames: 22

#include "capture.h"

#ifdef ARM9
main9:
    start_captures
    start_3d
    poke ENGINE_B, 0x00010405           @ mode 5 with BG2
    set16 ENGINE_B + 0x0C, BITMAP(0)
    upright ENGINE_B, 2, 0
    mov r7, #0
1:  to_line 192
    ldr r0, =SCENE_DISPCNT | BG0_IS_3D
    store IO, r0
    ldr r0, =WHOLE | BANK(2)
    tst r7, #4                          @ with the 2D layers or without
    orrne r0, r0, #FROM_3D
    ldr r1, =0x8480                     @ C is captured into, D is engine B's
    ldr r2, =ALL_ON
    tst r7, #1
    orrne r0, r0, #BANK(1)
    movne r1, r1, ror #8
    orrne r1, r1, r1, lsr #16
    eorne r2, r2, #SCREEN_SWAP
    store CAPCNT, r0
    ldr r12, =VRAMCNT_A + 2
    strh r1, [r12]
    ldr r12, =POWCNT1
    strh r2, [r12]
    cmp r7, #10
    blt 2f
    tst r7, #1
    bne 4f
2:  mov r4, r7, lsl #5
    tst r7, #1
    beq 3f
    picture picture_1, r4
    b 4f
3:  picture picture_2, r4
4:  add r7, r7, #1
    cmp r7, #18
    blt 1b
    to_line 192
    finish
    fill_code
    pictures
#else
main7:
    done
#endif
