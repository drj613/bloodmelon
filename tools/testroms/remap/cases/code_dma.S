@ SPDX-License-Identifier: GPL-3.0-or-later
@ DMA writes over code that has run: main RAM and shared WRAM from the ARM9, main RAM and
@ ARM7 WRAM from the ARM7. The ARM9's DMA cannot reach the ITCM.
#include "common.h"

#define DMA3    0x040000D4
#define GO32    0x84000000       /* enable, 32-bit words, start at once */
#define GO16    0x80000000

    .macro dma source, dest, control
    ldr r0, =DMA3
    ldr r1, =\source
    ldr r2, =\dest
    ldr r3, =\control
    stmia r0, {r1-r3}
    nop
    nop
    .endm

    .macro rewrite at
    routine \at, 1
    run \at, 1
    dma new2, \at, GO32 + 1
    run \at, 2
    dma new3, \at, GO16 + 1             @ one halfword: the immediate
    run \at, 3
    dma new4, \at, GO32 + 2
    run \at, 4
    .endm

#ifdef ARM9
main9:
    rewrite ROUTINES
    pool
    mov r1, #0
    ldr r0, =0x04000247
    strb r1, [r0]
    rewrite 0x03000100
    pool

    routine 0x00001000, 1
    run 0x00001000, 1
    dma new2, 0x00001000, GO32 + 1      @ lands nowhere
    run 0x00001000, 1
    done
#else
main7:
    rewrite 0x03800100
    pool
    rewrite ROUTINES + 0x1000
    pool
    done
#endif
    .balign 4
new2:
    .word MOV_R0 + 2
new3:
    .word MOV_R0 + 3
new4:
    .word MOV_R0 + 4, BX_LR
