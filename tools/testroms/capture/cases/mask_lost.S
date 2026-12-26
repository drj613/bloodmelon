@ SPDX-License-Identifier: GPL-3.0-or-later
@ A shadow mask is drawn without antialiasing after a picture that nothing reads. The next
@ frame captures its picture.
@ frames: 7
@ stops: a shadow mask without antialiasing needs pixels from a skipped frame

#include "capture.h"

#ifdef ARM9
main9:
    start_captures
    start_3d
    mov r7, #0
    to_line 192
    picture picture_1, r7
    to_line 192
    set16 DISP3DCNT, 0x0009             @ no antialiasing
    picture shadow, r7
    to_line 192
    to_line 192
    poke CAPCNT, WHOLE | FROM_3D | BANK(2)
    to_line 192
    finish
    fill_code
    pictures

    @ a mask has polygon ID 0, and its shadow falls on what is nearer than the mask
shadow:
    .word 0x2A, 0
    quad OPAQUE, -0xB00, -0xA00, 0x900, 0xC00, 0x200, 0x7C1F, 0x03FF, 0x7FE0, 0x001F
    quad 0x001000F0, -0x400, -0xE00, 0xE00, 0x300, 0x300, 0, 0, 0, 0
    quad 0x021000F0, -0x400, -0xE00, 0xE00, 0x300, 0x100, 0, 0, 0, 0
    swap_buffers
#else
main7:
    done
#endif
