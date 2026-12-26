@ SPDX-License-Identifier: GPL-3.0-or-later
@ With source A weighted zero, a blend can finish after its 3D picture is gone.
@ frames: 6

#include "capture.h"

#ifdef ARM9
main9:
    start_captures
    start_3d
    mov r7, #0
    to_line 192
    picture picture_1, r7
    to_line 220
    set16 POWCNT1, ALL_ON & ~RENDERING_ON
    poke IO, (SCENE_DISPCNT & ~0x30000) | VRAM_BLOCK(3)
    poke CAPCNT, WHOLE | BLEND | FROM_3D | BANK(2) | (16 << 8)
    to_line 192
    finish
    fill_code
    pictures
#else
main7:
    done
#endif
