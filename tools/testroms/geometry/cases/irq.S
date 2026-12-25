@ SPDX-License-Identifier: GPL-3.0-or-later
@ The FIFO's interrupt is a level: in both modes, raised again by every write of IF while
@ the FIFO holds it, dropped when it stops, taken after a halt and by a handler.

#include "geometry.h"

#define IF          IRQS + 0x14
#define GXSTAT      GX + STAT
#define LESS_HALF   0x40000000
#define EMPTY       0x80000000
#define IRQ_VECTOR  0x38            @ where the vectors in ITCM look up the IRQ handler
@ on, 32 bits to a fixed destination, at the FIFO's request, 8 words
#define REQUESTED_8 0xBC400008

#ifdef ARM9
    .macro flags
    peek IF
    .endm

    .macro boxes n
    mov r1, #\n * 3
    mov r0, #0x100
9006:
    str r0, [r8, #0x70 * 4]
    subs r1, r1, #1
    bne 9006b
    .endm

main9:
    start
    draw_scene
    idle
    irqs IRQ_GXFIFO
    flags
    poke GXSTAT, EMPTY              @ already empty
    flags
    poke IF, IRQ_GXFIFO             @ raised again
    flags
    poke16 IF, 0
    flags
    poke16 IF + 2, 0x20
    flags
    poke8 IF + 2, 0x20
    flags
    poke8 IF, 0xFF
    flags
    poke GXSTAT, 0                  @ no mode, no interrupt
    flags
    poke16 GX + STAT + 2, 0x4000
    flags
    stat
    poke8 GX + STAT + 3, 0x80
    flags
    stat
    poke8 GX + STAT + 1, 0x80
    stat

    poke GXSTAT, LESS_HALF
    flags
    boxes 60                        @ above half: the next check drops it
    flags
    poke IF, IRQ_GXFIFO
    flags
    wake                            @ until the FIFO is less than half full
    stat
    time
    idle
    flags

    poke GXSTAT, EMPTY
    boxes 40
    poke IF, IRQ_GXFIFO
    flags
    wake
    stat
    time
    idle

    @ exactly half: with the engine frozen the FIFO takes 127 entries and then one more,
    @ and a DMA channel that waits for its request is turned on
    poke GXSTAT, 0
    line 0
    gx 0x50, 0
    stat
    stat
    mov r1, #4 + 127                @ the pipe takes four
    mov r0, #2
3:  str r0, [r8, #0x10 * 4]
    subs r1, r1, #1
    bne 3b
    poke GXSTAT, LESS_HALF
    flags
    str r0, [r8, #0x10 * 4]
    poke IF, IRQ_GXFIFO
    flags
    ldr r0, =zeros
    ldr r1, =DMA0
    str r0, [r1]
    poke DMA0 + 4, GX
    poke DMA0 + 8, REQUESTED_8
    peek DMA0 + 8
    stat
    line 200                        @ the swap ends
    idle
    peek DMA0 + 8
    flags

    @ a handler, entered until it turns the mode off
    poke GXSTAT, 0
    poke IF, IRQ_GXFIFO
    ldr r0, =handler
    mov r1, #IRQ_VECTOR
    str r0, [r1]
    mov r10, #3
    msr cpsr_c, #0x5F               @ IRQs on
    poke GXSTAT, EMPTY
    nop
    nop
1:  cmp r10, #0
    bgt 1b
    stat
    flags
    mov r10, #2
    boxes 60
    poke GXSTAT, LESS_HALF
2:  stat
    cmp r10, #0
    bgt 2b
    time
    idle
    flags
    msr cpsr_c, #0xDF
    finish
    .ltorg

handler:
    push {r0, r1}
    ldr r1, =IRQS
    ldr r0, [r1, #0x14]
    str r0, [r11]
    str r0, [r1, #0x14]             @ acknowledged, and raised again while the level holds
    ldr r0, [r1, #0x14]
    str r0, [r11]
    ldr r1, =GXSTAT
    ldr r0, [r1]
    str r0, [r11]
    subs r10, r10, #1
    movle r0, #0
    strle r0, [r1]
    ldrle r1, =IRQS
    movle r0, #IRQ_GXFIFO
    strle r0, [r1, #0x14]
    pop {r0, r1}
    subs pc, lr, #4
    .ltorg
zeros:
    .rept 8
    .word 0
    .endr
    geometry_routines
#else
    only_arm9
#endif
