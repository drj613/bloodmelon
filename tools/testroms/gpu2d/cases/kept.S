@ SPDX-License-Identifier: GPL-3.0-or-later
@ A sprite line that is shown long after it was drawn. An engine that is off keeps the
@ last one, with the object window and the horizontal mosaic that composition applied to
@ it, and a line composed after it is on again shows it. OAM, DISPCNT and the mosaic
@ sizes are changed in between. Three rounds: both engines off, then A alone, then B alone.
@ frames: 46

#include "common.h"
#include "gpu2d.h"
#include "scene.h"

#ifdef ARM9
    .macro next_frame
    past_line 200
    at_line 200
    .endm

    @ switches off the engines the round switches off
    .macro off
    ldr r12, =POWCNT1
    strh r6, [r12]
    .endm

    .macro on
    set16 POWCNT1, ALL_ON
    .endm

    @ new sprites 0 to 7 of both engines, before the line's HBlank
    .macro new_sprites seed
    fill_random OAM_A, 16, \seed
    fill_random OAM_B, 16, \seed
    .endm

main9:
    set_scene
    @ sprites 8 and 9 of both engines stay put: 64 x 64, with mosaic, over lines 80 to
    @ 143 and 160 to 223, so the lines kept here have pixels for the mosaic to act on
    .irp oam, OAM_A, OAM_B
    set16 \oam + 0x40, 0x1000 + 80
    set16 \oam + 0x42, 0xC000 + 60
    set16 \oam + 0x44, 0x20
    set16 \oam + 0x48, 0x1000 + 160
    set16 \oam + 0x4A, 0xC000 + 150
    set16 \oam + 0x4C, 0x40
    .endr
    mov r8, #0
round:
    ldr r6, =ALL_ON - ENGINE_A_ON - ENGINE_B_ON
    cmp r8, #1
    ldreq r6, =ALL_ON - ENGINE_A_ON
    cmp r8, #2
    ldreq r6, =ALL_ON - ENGINE_B_ON

    next_frame                      @ off in mid-frame, on two frames on, with other sizes
    both 0x4C, 0x2512
    at_line 100                     @ the sprites for line 100 are drawn: what they read
    new_sprites 0x2468ACE0          @ changes before the line is composed again
    dispcnt SCENE_DISPCNT - 0x10    @ (two-dimensional sprite tiles)
    off
    next_frame
    next_frame
    at_line 50
    on
    both 0x4C, 0x3900
    new_sprites 0x10203040

    next_frame                      @ off after line 191 was composed, past line 262
    both 0x4C, 0x1C21
    dispcnt SCENE_DISPCNT
    next_frame
    off
    next_frame
    at_line 30
    on
    both 0x4C, 0x0400
    new_sprites 0x50607080

    next_frame                      @ line 191 composed twice from one sprite line, each
    both 0x4C, 0x5300               @ with its own size, and shown a third time
    next_frame
    off
    at_line 191
    on
    both 0x4C, 0x2200
    at_line 200
    off
    at_line 120
    on
    both 0x4C, 0x0000
    new_sprites 0x0F1E2D3C

    next_frame                      @ forced blank and no sprites in the middle
    both 0x4C, 0x4600
    at_line 70
    dispcnt SCENE_DISPCNT + 0x80    @ sprites are drawn and not composed
    at_line 90
    dispcnt SCENE_DISPCNT - 0x1000  @ and here the line is cleared
    at_line 110
    dispcnt SCENE_DISPCNT
    at_line 140
    off
    at_line 160
    on

    next_frame                      @ off in mid-frame while forced blank, over two frames
    both 0x4C, 0x7F00
    at_line 40
    dispcnt SCENE_DISPCNT + 0x80
    at_line 60
    off
    next_frame
    on
    dispcnt SCENE_DISPCNT
    at_line 61
    off
    at_line 130
    on

    add r8, r8, #1
    cmp r8, #3
    blt round
    next_frame
    next_frame
    done

    fill_code
#endif

#ifdef ARM7
main7:
    done
#endif
