@ SPDX-License-Identifier: GPL-3.0-or-later
@ Resizes and disables the ITCM under data and under the running code: over main RAM,
@ away from under itself, and over the DTCM.
#include "common.h"

#define ROUTINE_AT   0x00001000      /* in the ITCM */
#define OVER_BASE    0x02002000      /* the page `over_code` is linked at */

#ifdef ARM9
    .macro itcm setting
    mov r0, #\setting
    ITCM(r0)
    .endm

main9:
    routine ROUTINE_AT, 0x33
    run ROUTINE_AT, 0x33
    run ROUTINE_AT + 0x8000, 0x33       @ 32 KB repeat up to the size
    run ROUTINE_AT + 0x1000000, 0x33
    holds ROUTINE_AT + 0x8000, 0xE3A00033
    holds ROUTINE_AT + 0x8000, 0xE3A00033

    itcm 0x0C                           @ 32 KB: the repeats are gone
    holds ROUTINE_AT + 0x8000, 0
    holds ROUTINE_AT, 0xE3A00033
    itcm 0x06                           @ 4 KB: page 1 is not ITCM
    holds ROUTINE_AT, 0
    holds 0x00000FFC, 0
    itcm 0x00                           @ 512 bytes: a page only partly ITCM
    holds 0x00000000, 0xE59FF018        @ the first vector
    holds 0x00000200, 0
    itcm 0x20
    holds ROUTINE_AT, 0xE3A00033
    holds ROUTINE_AT + 0x8000, 0xE3A00033

    @ the DTCM under the ITCM is hidden until the ITCM shrinks
    ldr r0, =0x01000000 + 0x0A
    DTCM(r0)
    poke 0x01000000, 0x1111             @ goes to the ITCM
    holds 0x01000000, 0x1111
    itcm 0x0C
    holds 0x01000000, 0                 @ now the DTCM, never written here
    poke 0x01000000, 0x2222
    holds 0x01000000, 0x2222
    itcm 0x20
    holds 0x01000000, 0x1111
    itcm 0x0C
    holds 0x01000000, 0x2222
    itcm 0x20
    ldr r0, =DTCM_HOME + 0x0A
    DTCM(r0)

    @ the ITCM grown over main RAM, under the code that grows it
    ldr r4, =OVER_BASE
    ldr r5, =0x2000                     @ OVER_BASE within the ITCM
    add r6, r5, #0x400
copy:
    ldr r0, [r4], #4
    str r0, [r5], #4
    cmp r5, r6
    blo copy
    ldr r0, =0x2000 + (patch - over_code)
    ldr r1, =MOV_R0 + 0x77              @ the ITCM copy says 0x77, main RAM says 0x11
    str r1, [r0]
    bl over_code
    tell r0
    expect r0, 0x77
    tell r1
    expect r1, 0x11
    bl over_code
    tell r0

    @ the same by the control register: off, grown while off, on again
    ldr r0, =0x2000 + (patch_on - over_code)
    ldr r1, =MOV_R0 + 0x77
    str r1, [r0]
    ldr r1, =CTRL_BASE - CTRL_ITCM
    ldr r2, =CTRL_BASE
    bl by_control
    tell r0
    expect r0, 0x77
    tell r1
    expect r1, 0x11

    @ the ITCM turned off by code running in it: the two instructions already fetched
    @ still run, and nothing after them exists
    ldr r0, =ROUTINE_AT + 0x800
    adr r1, off_itself
    ldmia r1, {r2-r5}
    stmia r0, {r2-r5}
    ldr r1, =CTRL_BASE - CTRL_ITCM
    ldr r2, =ROUTINE_AT + 0x800
    mov r0, #0
    blx r2
    ldr r1, =CTRL_BASE
    CONTROL(r1)
    tell r0
    expect r0, 0x55
    run ROUTINE_AT, 0x33
    done

off_itself:
    CONTROL(r1)
    mov r0, #0x55
    bx lr
    mov r0, #0x66

    .ltorg

    .balign 0x2000
over_code:
    mov r2, #0x22                       @ 64 MB: everything up to 0x04000000 is ITCM
    ITCM(r2)
    nop
    nop
patch:
    mov r0, #0x11                       @ fetched from the ITCM copy
    nop
    nop
    mov r2, #0x20
    ITCM(r2)
    nop
    nop
    nop
    ldr r1, patch                       @ main RAM data again
    and r1, r1, #0xFF
    bx lr

by_control:
    CONTROL(r1)                         @ no exception may happen: the vectors are gone
    mov r0, #0x22
    ITCM(r0)
    CONTROL(r2)                         @ on, 64 MB: what follows comes from the ITCM
    nop
    nop
patch_on:
    mov r0, #0x11
    nop
    nop
    mov r3, #0x20
    ITCM(r3)
    nop
    nop
    nop
    ldr r1, patch_on
    and r1, r1, #0xFF
    bx lr
#else
main7:
    done
#endif
