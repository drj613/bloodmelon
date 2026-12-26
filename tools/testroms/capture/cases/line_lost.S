@ SPDX-License-Identifier: GPL-3.0-or-later
@ A VBlank takes the polygons of a new picture, and a VCOUNT write leaves out line 215,
@ which would have drawn it. The next frame captures the picture before that one.
@ frames: 7
@ stops: a VCOUNT write skipped line 215 and the previous 3D picture is no longer available

#include "capture.h"

#ifdef ARM9
main9:
    start_captures
    start_3d
    mov r7, #0
    to_line 192
    picture picture_1, r7
    to_line 192
    picture picture_2, r7
    to_line 200
    to_line 200
    set16 VCOUNT_AT, 230
    poke CAPCNT, WHOLE | FROM_3D | BANK(2)
    to_line 192
    finish
    fill_code
    pictures
#else
main7:
    done
#endif
