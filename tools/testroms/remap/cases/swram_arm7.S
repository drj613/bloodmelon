@ SPDX-License-Identifier: GPL-3.0-or-later
@ Shared WRAM switched under the ARM7, which reads it, writes it and runs from it: step by
@ step, then while the ARM7 loops. The ARM7 cannot switch banks itself.
#include "common.h"

#define WRAMCNT  0x04000247
#define WRAMSTAT 0x04000241
#define SHARED   0x03000000

#ifdef ARM9
    .macro map value
    ldr r0, =WRAMCNT
    mov r1, #\value
    strb r1, [r0]
    .endm

    .macro step n, value
    map \value
    signal \n
    await \n
    .endm

main9:
    map 0                               @ all to the ARM9: fill both banks
    routine SHARED + 0x100, 0xC0
    routine SHARED + 0x4100, 0xC1
    poke SHARED + 0x200, 0xD0D0
    poke SHARED + 0x4200, 0xD1D1
    step 1, 3                           @ all to the ARM7
    step 2, 1                           @ bank 0 to the ARM7
    step 3, 2                           @ bank 1
    step 4, 0                           @ nothing: its own WRAM shows through
    step 5, 3
    step 6, 3

    signal 7                            @ then switch while the ARM7 loops
    mov r4, #24
    mov r5, #0
spin:
    map 0
    mov r6, #40
1:  subs r6, r6, #1
    bne 1b
    map 1
    mov r6, #40
1:  subs r6, r6, #1
    bne 1b
    map 2
    mov r6, #40
1:  subs r6, r6, #1
    bne 1b
    map 3
    mov r6, #40
1:  subs r6, r6, #1
    bne 1b
    subs r4, r4, #1
    bne spin
    signal 8
    await 8
    map 0
    holds SHARED + 0x300, 0x77
    holds SHARED + 0x4300, 0x77
    done
#else
    @ reads one address twice, calls into the bank, reports
    .macro see step, data, result
    await \step
    ldr r4, =SHARED + 0x200
    ldr r5, [r4]
    tell r5
    ldr r5, [r4]
    tell r5
    expect r5, \data
    run SHARED + 0x100, \result
    signal \step
    .endm

main7:
    routine 0x03800100, 0x7A            @ its own WRAM, seen when no bank is mapped
    poke 0x03800200, 0x7A7A
    see 1, 0xD0D0, 0xC0
    see 2, 0xD0D0, 0xC0
    see 3, 0xD1D1, 0xC1
    see 4, 0x7A7A, 0x7A
    see 5, 0xD0D0, 0xC0

    await 6
    ldr r0, =WRAMCNT                    @ ignored from this side
    mov r1, #0
    strb r1, [r0]
    ldr r0, =WRAMSTAT
    ldrb r1, [r0]
    tell r1
    expect r1, 3
    peek SHARED + 0x200
    signal 6

    @ run from the bank while it is switched away and back
    await 7
    mov r6, #0                          @ sum of everything seen
    ldr r7, =SHARED + 0x200
1:  ldr r1, =SHARED + 0x100
    call r1
    add r6, r0, r6, ror #7
    ldr r5, [r7]
    add r6, r5, r6, ror #7
    str r6, [r7, #0x40]
    ldr r5, [r7, #0x40]
    add r6, r5, r6, ror #7
    tell r6
    ldr r12, [r9]
    cmp r12, #8
    blt 1b
    mov r0, #0x77                       @ into both banks, now that the ARM9 has stopped
    ldr r1, =SHARED + 0x300
    ldr r2, =SHARED + 0x4300
    str r0, [r1]
    str r0, [r2]
    signal 8
    done
#endif
