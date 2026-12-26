@ SPDX-License-Identifier: GPL-3.0-or-later
@ What a composed line is made of: mosaic on every layer with sizes that change from line
@ to line, sprite palettes from banks F and G, object windows, the background modes,
@ blending, and OAM rewritten under the picture.
@ frames: 34

#include "common.h"
#include "gpu2d.h"
#include "scene.h"

#ifdef ARM9
    @ goes on in the next frame's VBlank, so what follows covers a whole frame
    .macro next_frame
    past_line 200
    at_line 200
    .endm

main9:
    set_scene
    next_frame

    next_frame                      @ sizes that change at every line, both engines
    mov r4, #0
1:  wait_line r4
    and r5, r4, #15
    orr r5, r5, r5, lsl #4
    orr r5, r5, r5, lsl #8
    eor r5, r5, r4, lsl #5
    ldr r6, =IO + 0x4C
    strh r5, [r6]
    ldr r6, =ENGINE_B + 0x4C
    strh r5, [r6]
    add r4, r4, #1
    cmp r4, #192
    blt 1b

    next_frame                      @ one size for a whole frame, sprites too
    both 0x4C, 0x5A3C
    next_frame                      @ two-dimensional sprite tiles
    dispcnt SCENE_DISPCNT - 0x10
    next_frame                      @ the wider bitmap sprite sheet
    dispcnt SCENE_DISPCNT + 0x40

    next_frame                      @ sprite palettes from G instead of F
    dispcnt SCENE_DISPCNT
    set8 VRAMCNT_F, 0x00
    set8 VRAMCNT_G, 0x85
    next_frame                      @ both: what each holds, or-ed
    set8 VRAMCNT_F, 0x85
    next_frame                      @ neither
    set8 VRAMCNT_F, 0x00
    set8 VRAMCNT_G, 0x00
    next_frame                      @ no extended palettes at all
    set8 VRAMCNT_F, 0x85
    dispcnt SCENE_DISPCNT - 0xC0000000

    next_frame                      @ the object window alone
    dispcnt SCENE_DISPCNT - 0x6000
    next_frame                      @ window 0 alone
    dispcnt SCENE_DISPCNT - 0xC000
    next_frame                      @ no window
    dispcnt SCENE_DISPCNT - 0xE000

    next_frame                      @ modes 0 to 4
    dispcnt SCENE_DISPCNT - 5
    next_frame
    dispcnt SCENE_DISPCNT - 4
    next_frame
    dispcnt SCENE_DISPCNT - 3
    next_frame
    dispcnt SCENE_DISPCNT - 2
    next_frame
    dispcnt SCENE_DISPCNT - 1
    next_frame                      @ mode 6: engine A's large bitmap
    poke IO, SCENE_DISPCNT + 1

    next_frame                      @ brighter and darker first targets
    dispcnt SCENE_DISPCNT
    both 0x50, 0x3FBF
    both 0x54, 9
    next_frame
    both 0x50, 0x3FFF
    next_frame                      @ alpha blending of every layer
    both 0x50, 0x3F7F
    both 0x52, 0x100A
    next_frame
    both 0x50, 0x3F41

    next_frame                      @ new sprites in mid-frame, and forced blank
    at_line 60
    fill_random OAM_A, 0x200, 0x16180339
    at_line 100
    dispcnt SCENE_DISPCNT + 0x80
    at_line 120
    dispcnt SCENE_DISPCNT
    next_frame
    next_frame
    done

    fill_code
#endif

#ifdef ARM7
main7:
    done
#endif
