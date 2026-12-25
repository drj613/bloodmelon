@ SPDX-License-Identifier: GPL-3.0-or-later
@ Execute permission taken away from a page, from outside and from the page itself, and
@ code that runs on into a closed page.
#include "common.h"

#define PAGE     ROUTINES                /* region 1 covers this 4 KB */
#define R1_PAGE  (PAGE + 0x17)

#ifdef ARM9
    .macro code_perm value
    ldr r0, =\value
    CODE_PERM(r0)
    .endm

main9:
    routine PAGE, 5
    ldr r0, =R1_PAGE
    REGION(1, r0)
    code_perm 0x33333303                @ region 1: no execution, but the unit is off
    run PAGE, 5
    ldr r0, =CTRL_BASE + CTRL_PU
    CONTROL(r0)
    run PAGE, 0                         @ aborts instead
    code_perm 0x33333333
    run PAGE, 5
    run PAGE, 5
    code_perm 0x33333303
    run PAGE, 0
    code_perm 0x33333333

    @ the page closes itself: it runs on, and aborts at its next jump
    ldr r4, =PAGE + 0x100
    adr r1, closes_itself
    ldmia r1, {r2, r3, r5-r8}
    stmia r4, {r2, r3, r5-r8}
    ldr r2, =0x33333303
    mov r0, #0
    call r4
    tell r0
    expect r0, 1                        @ ran to the jump, never reached the target

    @ the same jump with the page still open
    ldr r2, =0x33333333
    CODE_PERM(r2)
    mov r0, #0
    call r4
    tell r0
    expect r0, 2

    @ sequential execution crosses into a closed page without a check
    ldr r0, =PAGE + 0x0FFC
    ldr r1, =MOV_R0 + 7
    ldr r2, =BX_LR
    ldr r3, =PAGE + 0x1000
    str r1, [r0, #-4]
    str r1, [r0]
    str r2, [r3]
    ldr r0, =PAGE + 0x1017              @ region 2: the second page, closed
    REGION(2, r0)
    code_perm 0x33333033
    ldr r1, =PAGE + 0x0FF8
    call r1
    tell r0
    expect r0, 7
    mov r0, #0
    REGION(2, r0)

    ldr r0, =CTRL_BASE
    CONTROL(r0)
    done

closes_itself:
    CODE_PERM(r2)
    mov r0, #1
    b 1f
    nop
1:  mov r0, #2
    bx lr

    .ltorg
#else
main7:
    done
#endif
