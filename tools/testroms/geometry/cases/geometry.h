@ SPDX-License-Identifier: GPL-3.0-or-later
@ What the geometry programs share, on top of the main loop macros. Every read of an I/O
@ register is a record of the stream, which the replay compares, so a program only has to
@ read what it wants checked.
@
@ r8 is the base of the command ports: a command's own port is at r8 + 4 * command and
@ GXSTAT at r8 + 0x200. r0, r1 and r12 are scratch in every macro and routine here.

#include "../../mainloop/cases/mainloop.h"

#define GX          IO + 0x400
#define TM0         IO + 0x100
#define POWCNT1     IO + 0x304
#define VCOUNT      IO + 0x006
#define DMA0        IO + 0xB0
#define IRQ_GXFIFO  (1 << 21)
#define ALL_ON      0x820F          /* both screens' engines and both halves of the 3D engine */

#define STAT        0x200
#define COUNTS      0x204
#define POS_RESULT  0x220
#define VEC_RESULT  0x230
#define CLIP        0x240
#define VEC_MATRIX  0x280

#define END_LIST    .word -1

#ifdef ARM9
    @ powers the 3D engine, clears GXSTAT and starts a timer at the system clock
    .macro start
    ldr r8, =GX
    poke16 POWCNT1, ALL_ON
    poke TM0, 0x00800000
    poke GX + STAT, 0x8000
    .endm

    @ one entry through the command's own port
    .macro gx command, value
    ldr r0, =\value
    str r0, [r8, #\command * 4]
    .endm

    .macro stat
    ldr r0, [r8, #STAT]
    .endm

    .macro time
    ldr r12, =TM0
    ldrh r12, [r12]
    .endm

    @ waits until the engine is idle, reading GXSTAT all the way
    .macro idle
    bl wait_idle
    .endm

    .macro line n
    ldr r12, =VCOUNT
9005:
    ldrh r0, [r12]
    cmp r0, #\n
    bne 9005b
    .endm

    @ A block of geometry routines. Put it after `main9`'s code.
    .macro geometry_routines
    @ gives up after 0x6000 reads, so a frozen engine does not hang the program
wait_idle:
    mov r1, #0x6000
1:  ldr r0, [r8, #STAT]
    tst r0, #0x08000000
    beq 2f
    subs r1, r1, #1
    bne 1b
2:  time
    bx lr

    @ reads everything the engine lets a CPU read
results:
    push {r2-r7}
    ldr r0, [r8, #STAT]
    ldr r0, [r8, #COUNTS]
    add r1, r8, #POS_RESULT
    ldmia r1, {r2-r5}
    add r1, r8, #VEC_RESULT
    ldrh r0, [r1]
    ldrh r0, [r1, #2]
    ldrh r0, [r1, #4]
    add r1, r8, #CLIP
    ldmia r1!, {r2-r7}
    ldmia r1!, {r2-r7}
    ldmia r1!, {r2-r5}
    add r1, r8, #VEC_MATRIX
    ldmia r1!, {r2-r7}
    ldmia r1!, {r2-r4}
    pop {r2-r7}
    bx lr

    @ Writes the list at r2: words of a command, a count of entries and their parameters,
    @ ended by -1. r3 holds what runs after each command.
run_list:
    push {r3-r7, lr}
    mov r7, r3
1:  ldr r4, [r2], #4
    cmn r4, #1
    popeq {r3-r7, pc}
    ldr r5, [r2], #4
    add r6, r8, r4, lsl #2
2:  ldr r0, [r2], #4
    str r0, [r6]
    subs r5, r5, #1
    bne 2b
    mov lr, pc
    bx r7
    b 1b

    @ what `run_list` can run after each command: three reads of GXSTAT and of the timer
    @ while it works, then the wait for it and every result
measure:
    push {lr}
    stat
    stat
    stat
    time
    idle
    bl results
    pop {pc}

nothing:
    bx lr

    @ identity matrices, a full screen viewport and both faces of an opaque polygon, in
    @ position and vector matrix mode
scene:
    .word 0x10, 1, 0
    .word 0x15, 1, 0
    .word 0x10, 1, 3
    .word 0x15, 1, 0
    .word 0x10, 1, 2
    .word 0x15, 1, 0
    .word 0x60, 1, 0xBFFF0000
    .word 0x20, 1, 0x7FFF
    .word 0x29, 1, 0x001F00C0
    .word 0x40, 1, 0
    END_LIST
    .ltorg
    .endm

    .macro draw_scene
    ldr r2, =scene
    ldr r3, =nothing
    bl run_list
    .endm
#endif

#ifdef ARM7
    .macro only_arm9
main7:
    done
    .endm
#endif
