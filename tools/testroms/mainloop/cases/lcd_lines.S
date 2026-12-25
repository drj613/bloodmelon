@ SPDX-License-Identifier: GPL-3.0-or-later
@ The line counter. Both CPUs halt on every LCD interrupt and report DISPSTAT, VCOUNT and
@ IF while the ARM9 writes VCOUNT: the line itself, lower, higher, 192, 262, past 262 and
@ 511, by 8, 16 and 32 bits. The ARM9 asks for line 10, the ARM7 for line 258.

#include "mainloop.h"

#define VCOUNT_AT   IO + 6
#define EVENTS      IRQ_VBLANK | IRQ_HBLANK | IRQ_VCOUNT

    @ one LCD interrupt: DISPSTAT and VCOUNT in r3, the flags in r2
step:
    push {lr}
    wake
    ldr r3, =IO + 4
    ldr r3, [r3]
    tell r3
    tell r2
    pop {lr}
    bx lr

    @ steps to the HBlank of line r4
trace:
    push {lr}
1:  bl step
    tst r2, #IRQ_HBLANK
    beq 1b
    cmp r4, r3, lsr #16
    bne 1b
    pop {lr}
    bx lr
    .ltorg

    .macro to line
    ldr r4, =\line
    bl trace
    .endm

#ifdef ARM9
main9:
    poke16 IO + 4, (10 << 8) | 0x38
    irqs EVENTS
    @ frame 0
    to 10
    poke16 VCOUNT_AT, 10            @ the line again: its flag is still set, so no interrupt
    to 10
    to 14
    poke16 VCOUNT_AT, 4             @ back: the match comes a second time
    to 10
    poke16 VCOUNT_AT, 180           @ forward
    to 259
    poke16 VCOUNT_AT, 263           @ past 262: counts to 511, the VBlank flag stays
    to 266
    poke16 VCOUNT_AT, 508
    to 511
    @ frame 1: the flag is still set at line 192, so there is no VBlank interrupt
    to 193
    to 261
    poke16 VCOUNT_AT, 262           @ the line that follows anyway
    to 262                          @ clears the flag and ends the frame
    pool
    @ frame 2
    to 20
    poke IO + 4, (262 << 16) | (10 << 8) | 0x38
    to 262
    @ frame 3
    to 30
    poke16 VCOUNT_AT, 190
    to 191
    poke16 VCOUNT_AT, 192           @ the VBlank starts with this write pending
    to 200
    poke16 VCOUNT_AT, 192           @ back onto line 192: a write starts no VBlank
    to 200
    poke8 VCOUNT_AT, 5              @ 261 in two bytes
    poke8 VCOUNT_AT + 1, 1
    to 261
    signal 2
    finish
#else
main7:
    poke16 IO + 4, (2 << 8) | 0x80 | 0x38   @ line 258: bit 7 is bit 8 of the line
    irqs EVENTS
1:  bl step
    ldr r12, [r9]
    cmp r12, #2
    blt 1b
    poke IRQS + 0x10, 0
    done
#endif
