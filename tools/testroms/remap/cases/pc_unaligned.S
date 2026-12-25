@ SPDX-License-Identifier: GPL-3.0-or-later
@ A multiply writes the PC without a jump and leaves it unaligned. The ARM9 then runs the
@ unaligned words there, from main RAM and from ITCM. The ARM7's bus aligns.
#include "common.h"

#define PLACE     ROUTINES
#define MUL_PC    0xE00F0291             /* mul pc, r1, r2 */

    @ copies the bytes of `routine` to \at + \shift, sets the PC to them and checks r0
    .macro into at, shift, result
    ldr r3, =\at + \shift
    ldr r4, =shifted
    mov r5, #12
9010:
    ldrb r12, [r4], #1
    strb r12, [r3], #1
    subs r5, r5, #1
    bne 9010b
    mov r0, #0
    ldr r1, =\at + \shift - 4       @ the two words after the multiply run first
    mov r2, #1
    adr lr, 9011f
    .word MUL_PC
    nop
    nop
9011:
    tell r0
    expect r0, \result
    .endm

#ifdef ARM9
main9:
    ldr r0, =CTRL_BASE
    CONTROL(r0)
    into PLACE, 0, 5
    into PLACE + 0x100, 1, 5
    into PLACE + 0x200, 2, 5
    into PLACE + 0x300, 3, 5
    into 0x4000, 0, 5
    into 0x4100, 1, 5
    into 0x4200, 2, 5
    into 0x4300, 3, 5
    done
#else
main7:
    into PLACE + 0x1000, 0, 5
    done
#endif

    .balign 4
shifted:
    mov r0, #5
    bx lr
    nop
