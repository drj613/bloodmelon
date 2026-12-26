@ SPDX-License-Identifier: GPL-3.0-or-later
@ Engine A's line at every size and offset, into banks C and D.
@ frames: 22

#include "capture.h"

#ifdef ARM9
main9:
    start_captures
    mov r7, #0
1:  to_line 192
    mov r0, r7, lsl #18             @ the offset in bits 18 and 19, the size in 20 and 21
    orr r0, r0, #ENABLE
    eor r1, r7, r7, lsr #2
    and r1, r1, #1
    add r1, r1, #2
    orr r0, r0, r1, lsl #16
    ldr r12, =CAPCNT
    str r0, [r12]
    ldr r12, =IO + 0x10             @ BG0 moves, so that no two pictures are alike
    strh r7, [r12]
    add r7, r7, #1
    cmp r7, #16
    blt 1b
    to_line 192
    finish
    fill_code
#else
main7:
    done
#endif
