@ SPDX-License-Identifier: GPL-3.0-or-later
@ Data permissions: regions and permission registers changed between two accesses to one
@ address, with the protection unit off and on.
#include "common.h"

#define R1_AT(base)  ((base) + 0x17)     /* region setting: 4 KB, enabled */

#ifdef ARM9
    .macro region1 value
    ldr r0, =\value
    REGION(1, r0)
    .endm

    .macro data_perm value
    ldr r0, =\value
    DATA_PERM(r0)
    .endm

    .macro unit on
    ldr r0, =CTRL_BASE + \on
    CONTROL(r0)
    .endm

    @ reads VICTIM + off; r1 keeps 0xBAD when the read aborts
    .macro try_read off
    ldr r1, =0xBAD
    ldr r2, =VICTIM + \off
    ldmia r2, {r1}
    tell r1
    .endm

    .macro try_write off, value
    ldr r1, =\value
    ldr r2, =VICTIM + \off
    str r1, [r2]
    .endm

main9:
    poke VICTIM, 0x1000
    poke VICTIM + 0x1000, 0x2000

    @ region 1 closes the first page, which changes nothing while the unit is off
    data_perm 0x33333303
    region1 R1_AT(VICTIM)
    try_read 0
    try_read 0
    try_write 0, 0x1001
    aborts 0
    unit CTRL_PU
    try_read 0
    expect r1, 0xBAD
    try_write 0, 0x1002
    aborts 2
    try_read 0x1000                     @ the next page is region 0
    aborts 2
    unit 0
    try_read 0
    expect r1, 0x1001
    aborts 2

    @ open, then read only, then closed: the access just made must not be remembered
    unit CTRL_PU
    data_perm 0x33333333
    try_read 0
    try_write 0, 0x1003
    try_write 0, 0x1004
    try_read 0
    aborts 2
    data_perm 0x33333353                @ privileged read only
    try_write 0, 0x1005
    aborts 3
    try_read 0
    expect r1, 0x1004
    aborts 3
    data_perm 0x33333303                @ closed
    try_read 0
    expect r1, 0xBAD
    aborts 4
    data_perm 0x33333333
    try_read 0
    aborts 4

    @ the same through the two-bit permission register
    mov r0, #0x00FF
    orr r0, r0, #0xFF00
    bic r0, r0, #0x0C                   @ region 1: none
    mcr p15, 0, r0, c5, c0, 0
    try_read 0
    aborts 5
    orr r0, r0, #0x0C
    mcr p15, 0, r0, c5, c0, 0
    try_read 0
    aborts 5
    data_perm 0x33333303

    @ the region moves to the next page, grows over both, and is switched off
    region1 R1_AT(VICTIM + 0x1000)
    try_read 0
    try_read 0x1000
    expect r1, 0xBAD
    aborts 6
    region1 VICTIM + 0x19               @ 8 KB
    try_read 0
    try_read 0x1000
    aborts 8
    region1 0
    try_read 0
    try_read 0x1000
    aborts 8

    @ a higher region wins over a lower one, whichever changes last
    region1 R1_AT(VICTIM)
    try_read 0
    aborts 9
    ldr r0, =R1_AT(VICTIM)
    REGION(2, r0)
    try_read 0
    aborts 9
    mov r0, #0
    REGION(2, r0)
    try_read 0
    aborts 10

    @ a Thumb access aborts and is skipped by two bytes
    ldr r2, =VICTIM
    ldr r3, =thumb_read + 1
    blx r3
    tell r1
    expect r1, 0xBAD
    aborts 11

    @ a block transfer checks its first word only, as the reference does
    region1 R1_AT(VICTIM + 0x1000)
    ldr r2, =VICTIM + 0x0FF8
    ldmia r2, {r3-r6}
    tell r5
    tell r6
    stmia r2, {r3-r6}
    aborts 11
    ldr r2, =VICTIM + 0x1000
    ldmia r2, {r3-r4}
    stmia r2, {r3-r4}
    aborts 13

    @ A permission register write repaints only the regions whose field changed, over any
    @ higher region, as the reference does it. A region register write repaints them all.
    data_perm 0x33333313                @ region 1: privileged only
    ldr r0, =R1_AT(VICTIM + 0x1000)
    REGION(2, r0)                       @ region 2, over it: everyone
    try_read 0x1000
    data_perm 0x33333303                @ region 1 closed, which now covers region 2
    try_read 0x1000
    expect r1, 0xBAD
    aborts 14
    ldr r0, =R1_AT(VICTIM + 0x1000)
    REGION(2, r0)
    try_read 0x1000
    aborts 14
    unit 0
    done

    .thumb
thumb_read:
    ldr r1, =0xBAD
    ldmia r2!, {r1}
    movs r3, #0
    bx lr
    .ltorg
    .arm
#else
main7:
    done
#endif
