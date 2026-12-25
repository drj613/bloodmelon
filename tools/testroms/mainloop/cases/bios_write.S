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
    str r1, [r0]
    strh r1, [r0, #4]
    strb r1, [r0, #6]
    stmia r0, {r1, r2}
    tell r1
    bx lr
    .ltorg

#ifdef ARM9
main9:
    bl store
    finish
#else
main7:
    bl store
    done
#endif
