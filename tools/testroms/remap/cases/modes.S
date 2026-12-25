@ SPDX-License-Identifier: GPL-3.0-or-later
@ Privileged and user mode around pages only one of them may use: the same page is read,
@ written or jumped into right before and right after the mode changes, by each way there
@ is to change it.
#include "common.h"

#define R1_PAGE  (VICTIM + 0x17)
#define R2_PAGE  (ROUTINES + 0x17)
#define USER     0x10
#define SYSTEM   0x1F

#ifdef ARM9
    @ r1 keeps 0xBAD when the read aborts
    .macro try_read
    ldr r1, =0xBAD
    ldr r2, =VICTIM
    ldmia r2, {r1}
    tell r1
    .endm

    .macro try_write
    ldr r2, =VICTIM
    str r1, [r2]
    .endm

    .macro to_user
    msr cpsr_c, #USER
    .endm

    .macro to_system
    swi 0
    .endm

main9:
    poke VICTIM, 0x600D
    routine ROUTINES, 3
    ldr r0, =R1_PAGE                    @ region 1: privileged only
    REGION(1, r0)
    ldr r0, =R2_PAGE
    REGION(2, r0)
    ldr r0, =0x33333313
    DATA_PERM(r0)
    ldr r0, =0x33333133                 @ region 2: privileged execution only
    CODE_PERM(r0)
    ldr r0, =CTRL_BASE + CTRL_PU
    CONTROL(r0)

    @ by msr
    try_read
    try_write
    try_read
    to_user
    try_read
    expect r1, 0xBAD
    try_write
    aborts 2
    to_system
    try_read
    expect r1, 0x600D
    aborts 2
    run ROUTINES, 3
    to_user
    run ROUTINES, 0
    to_system
    run ROUTINES, 3

    @ by an exception return: movs pc
    msr cpsr_c, #0xD3                   @ supervisor
    mov r0, #USER
    msr spsr_cxsf, r0
    try_read
    adr lr, user1
    movs pc, lr
user1:
    try_read
    expect r1, 0xBAD
    aborts 3
    to_system
    try_read

    @ by an exception return: a block load with the pc and the S bit
    msr cpsr_c, #0xD3
    mov r0, #USER
    msr spsr_cxsf, r0
    adr r0, user2
    push {r0}
    try_read
    ldmfd sp!, {pc}^
user2:
    try_read
    expect r1, 0xBAD
    aborts 4
    to_system
    pool

    @ a block transfer of the user registers does not change what is allowed
    msr cpsr_c, #0xD3
    ldr r2, =VICTIM
    ldmia r2, {r8, r9}^
    nop
    ldr r9, =FLAGS
    try_read
    expect r1, 0x600D
    aborts 4
    msr cpsr_c, #0xDF

    @ a page that only privileged code may run: it changes mode and jumps within itself
    ldr r0, =0x33333133
    CODE_PERM(r0)
    ldr r4, =ROUTINES + 0x100
    adr r1, leaves
    ldmia r1, {r2, r3, r5-r8}
    stmia r4, {r2, r3, r5-r8}
    mov r0, #0
    call r4
    tell r0
    expect r0, 1
    to_system

    @ An aborted STM of the user registers ends with the banks swapped, as the reference
    @ does it: the handler runs with the system sp and lr, and returns through that lr.
    ldr r0, =0x33333303
    DATA_PERM(r0)
    ldr r2, =VICTIM
    adr lr, 1f
    add lr, lr, #4
    stmia r2, {r13}^
1:  tell sp
    tell lr
    ldr sp, =0x022F0000
    aborts 5

    ldr r0, =CTRL_BASE
    CONTROL(r0)
    done

leaves:
    msr cpsr_c, #USER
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
