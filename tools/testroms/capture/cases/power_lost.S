@ SPDX-License-Identifier: GPL-3.0-or-later
@ 3D rendering is switched off after line 215, which empties the registers and polygons of a
@ picture that the next frame captures.
@ frames: 6
@ stops: 3D rendering lost power before the skipped picture could be drawn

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
    poke CAPCNT, WHOLE | FROM_3D | BANK(2)
    to_line 192
    finish
    fill_code
    pictures
#else
main7:
    done
#endif
