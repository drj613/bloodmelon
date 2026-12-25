@ SPDX-License-Identifier: GPL-3.0-or-later
@ Writes to each CPU's BIOS by every width. They change nothing, and the stream records
@ them as memory accesses.

#include "mainloop.h"

#ifdef ARM9
#define BIOS 0xFFFF0100
#else
#define BIOS 0x00000100
#endif

store:
    ldr r0, =BIOS
    ldr r1, =0x12345678
    ldr r2, =0x9ABCDEF0
    str r1, [r0]
    strh r1, [r0, #4]
    strb r1, [r0, #6]
    stmia r0, {r1, r2}
    tell r1
    bx lr
    .ltorg

@ Beside each BIOS: the other CPU's address and the first one past its own. These are
@ plain writes to the bus.
#ifdef ARM9
main9:
    bl store
    mov r0, #6                      @ ITCM ends at 4 KiB, so 0x2000 is on the bus
    ITCM(r0)
    mov r0, #0x2000
    str r1, [r0]
    ldr r0, =0xFFFF1000
    str r1, [r0]
    finish
#else
main7:
    bl store
    ldr r0, =0x4000
    str r0, [r0]
    ldr r1, =0xFFFF0100
    str r0, [r1]
    done
#endif
