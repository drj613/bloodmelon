@ SPDX-License-Identifier: GPL-3.0-or-later
@ What the 2D engine programs share. A program includes this after common.h.

#define IO         0x04000000
#define ENGINE_B   0x04001000
#define VCOUNT_AT  (IO + 6)
#define POWCNT1    (IO + 0x304)
#define VRAMCNT    (IO + 0x240)
#define ALL_ON     0x820F
#define ENGINE_A_ON 0x0002
#define ENGINE_B_ON 0x0200
#define SCREEN_SWAP 0x8000

    .macro set16 addr, value
    ldr r12, =\addr
    ldr r0, =\value
    strh r0, [r12]
    .endm

    .macro set8 addr, value
    ldr r12, =\addr
    ldr r0, =\value
    strb r0, [r12]
    .endm

    @ waits until VCOUNT reads n
    .macro at_line n
    ldr r12, =VCOUNT_AT
9005:
    ldrh r0, [r12]
    ldr r1, =\n
    cmp r0, r1
    bne 9005b
    .endm

    @ waits until VCOUNT reads something else than n
    .macro past_line n
    ldr r12, =VCOUNT_AT
9006:
    ldrh r0, [r12]
    ldr r1, =\n
    cmp r0, r1
    beq 9006b
    .endm

    @ ends the frame after the line that follows: a VCOUNT of 511 is the other line at
    @ whose HBlank a frame ends, and no counter starts over there. A check that saves the
    @ console after each frame sees the counters as they are at this point.
    .macro snap
    set16 VCOUNT_AT, 511
    at_line 511
    past_line 511
    @ the constants so far, within a load's reach of their instructions
    b 9007f
    .ltorg
9007:
    .endm
