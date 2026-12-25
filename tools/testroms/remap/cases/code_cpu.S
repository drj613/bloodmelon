@ SPDX-License-Identifier: GPL-3.0-or-later
@ Each CPU writes over code it has already run, by every kind of store, and runs it again:
@ main RAM, ITCM, shared WRAM and ARM7 WRAM, and the instructions just ahead of the store.
#include "common.h"

    @ run, store over it, run again
    .macro rewrite at
    routine \at, 1
    run \at, 1
    ldr r2, =\at
    ldr r0, =MOV_R0 + 2
    str r0, [r2]
    run \at, 2
    ldr r2, =\at
    mov r0, #3
    strb r0, [r2]                       @ the immediate byte
    run \at, 3
    ldr r2, =\at
    ldr r0, =MOV_R0 + 4
    strh r0, [r2]                       @ the low half
    run \at, 4
    ldr r2, =\at
    ldr r0, =MOV_R0 + 5
    ldr r1, =BX_LR
    stmia r2, {r0, r1}
    run \at, 5
    ldr r2, =\at
    ldr r0, =MOV_R0 + 6
    swp r0, r0, [r2]
    run \at, 6
    .endm

    @ the two instructions after a store are already fetched; the third is not
    .macro ahead
    ldr r4, =MOV_R0 + 9
    mov r0, #0
    adr r2, 1f
    str r4, [r2]
    nop
1:  mov r0, #1
    tell r0
    adr r2, 2f
    str r4, [r2]
    nop
    nop
2:  mov r0, #1
    tell r0
    expect r0, 9
    .endm

#ifdef ARM9
main9:
    rewrite ROUTINES
    pool
    rewrite 0x00001000                  @ ITCM
    pool

    @ an ITCM routine changed through a repeat address
    routine 0x00001000, 1
    run 0x00001000, 1
    ldr r2, =0x01009000
    ldr r0, =MOV_R0 + 7
    str r0, [r2]
    run 0x00001000, 7

    mov r1, #0
    ldr r0, =0x04000247
    strb r1, [r0]
    rewrite 0x03000100                  @ shared WRAM
    pool
    ahead

    @ a Thumb routine
    ldr r2, =ROUTINES + 0x40
    ldr r0, =(THUMB_BX_LR << 16) + THUMB_MOV_R0 + 1
    str r0, [r2]
    run ROUTINES + 0x41, 1
    ldr r2, =ROUTINES + 0x40
    mov r0, #2
    strb r0, [r2]
    run ROUTINES + 0x41, 2
    done
#else
main7:
    rewrite 0x03800100                  @ its own WRAM
    pool
    rewrite ROUTINES + 0x1000
    pool
    ahead
    done
#endif
