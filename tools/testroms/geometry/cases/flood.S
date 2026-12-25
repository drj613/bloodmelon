@ SPDX-License-Identifier: GPL-3.0-or-later
@ More commands than the FIFO holds: written by the CPU, by block writes that run past the
@ stall queue's 64 entries, by a DMA started at once and by a DMA that follows the FIFO's
@ requests. The last part floods a frozen engine after SWAP_BUFFERS. The timer counts 64
@ cycles.

#include "geometry.h"

#define SOURCE      VICTIM
#define WORDS       0x400
#define IRQ_DMA0    (1 << 8)
@ on, 32 bits, fixed destination
#define TO_PORT     0x84400000
#define AT_REQUEST  0x38000000
#define THEN_IRQ    0x40000000

#ifdef ARM9
    @ eleven words of four commands each, a push and three identities: twice as much as
    @ the stall queue holds. r9 and r11 are lent to it until `repaid`.
    .macro burst
    stmia r8, {r1-r7, r9-r11, lr}
    .endm

    .macro repaid
    ldr r9, =FLAGS
    ldr r11, =0x05000000
    .endm

main9:
    start
    draw_scene
    idle
    poke TM0, 0x00810000
    bl box_tests
    bl load_burst
    burst
    burst
    burst
    burst
    stat
    time
    repaid
    bl report
    bl box_tests
    bl load_burst
    burst
    stat
    burst
    stat
    time
    repaid
    bl report

    @ a DMA's words stop at the FIFO's end and go on as it drains
    ldr r1, =SOURCE
    ldr r0, =0x11151515
    mov r2, #WORDS
1:  str r0, [r1], #4
    subs r2, r2, #1
    bne 1b
    poke DMA0, SOURCE
    poke DMA0 + 4, GX
    time
    poke DMA0 + 8, TO_PORT + 300
    time
    peek DMA0 + 8
    bl report

    @ one that the FIFO starts, 112 words at a time
    irqs IRQ_DMA0
    poke DMA0, SOURCE
    poke DMA0 + 8, TO_PORT + AT_REQUEST + THEN_IRQ + WORDS
    mov r4, #40
2:  stat
    peek DMA0 + 8
    time
    subs r4, r4, #1
    bne 2b
    wake
    time
    bl report
    irqs 0

    @ a frozen engine: the CPU stalls until VBlank
    line 200
    poke GX + 0x140, 0
    bl load_burst
    .rept 8
    burst
    .endr
    time
    repaid
    peek16 VCOUNT
    stat
    bl report
    finish
    .ltorg

report:
    push {lr}
    stat
    idle
    bl results
    pop {pc}

    @ 80 box tests, three entries each, to hold the FIFO nearly full
box_tests:
    mov r1, #240
    mov r0, #0x100
1:  str r0, [r8, #0x70 * 4]
    subs r1, r1, #1
    bne 1b
    bx lr

load_burst:
    ldr r1, =0x11151515
    ldr r2, =0x15111515
    mov r3, r1
    mov r4, r2
    mov r5, r1
    mov r6, r2
    mov r7, r1
    mov r10, r2
    mov r9, r1
    mov r11, r2
    push {lr}
    mov lr, r1
    pop {pc}
    .ltorg
    geometry_routines
#else
    only_arm9
#endif
