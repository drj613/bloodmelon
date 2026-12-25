@ SPDX-License-Identifier: GPL-3.0-or-later
@ Shared WRAM switched under the ARM9, which reads it, writes it and runs from it, while
@ the ARM7 reads its side.
#include "common.h"

#define WRAMCNT  0x04000247
#define BANK0    0x03000000
#define BANK1    0x03004000

#ifdef ARM9
    .macro map value
    ldr r0, =WRAMCNT
    mov r1, #\value
    strb r1, [r0]
    .endm

main9:
    map 0                               @ all 32 KB
    poke BANK0 + 0x200, 0xA0A0
    poke BANK1 + 0x200, 0xB1B1
    routine BANK0 + 0x100, 0xA0
    routine BANK1 + 0x100, 0xB1
    signal 1
    await 1

    @ one address, read before and after each switch
    holds BANK0 + 0x200, 0xA0A0
    map 1                               @ the ARM9 gets bank 1
    holds BANK0 + 0x200, 0xB1B1
    holds BANK0 + 0x200, 0xB1B1
    run BANK0 + 0x100, 0xB1
    map 2                               @ bank 0
    holds BANK0 + 0x200, 0xA0A0
    run BANK0 + 0x100, 0xA0
    map 3                               @ nothing
    holds BANK0 + 0x200, 0
    poke BANK0 + 0x200, 0xDEAD
    holds BANK0 + 0x200, 0
    map 0
    holds BANK0 + 0x200, 0xA0A0
    holds BANK1 + 0x200, 0xB1B1
    run BANK1 + 0x100, 0xB1
    signal 2
    await 2

    @ the bank under the running code is switched: fetches stay with the old bank until
    @ a jump from another region, data reads move at once
    map 0
    ldr r4, =BANK0 + 0x400
    ldr r5, =BANK1 + 0x400
    adr r0, switches
    ldmia r0, {r1-r3, r6}
    stmia r4, {r1-r3, r6}
    stmia r5, {r1-r3, r6}
    ldr r0, =MOV_R0 + 0xB7              @ only bank 1 returns 0xB7
    str r0, [r5, #8]
    map 2                               @ bank 0 for the ARM9
    ldr r2, =WRAMCNT
    mov r3, #1                          @ then bank 1, switched by the code itself
    ldr r6, =BANK0 + 0x200
    call r4                             @ runs on in bank 0, reads bank 1
    tell r0
    tell r1
    expect r0, 0xA7
    expect r1, 0xB1B1
    call r4                             @ the jump in from main RAM finds bank 1
    tell r0
    expect r0, 0xB7
    signal 3
    done

switches:
    strb r3, [r2]
    ldr r1, [r6]
    mov r0, #0xA7
    bx lr
    .ltorg
#else
main7:
    await 1
    peek 0x03000000 + 0x200
    signal 1
    peek 0x03000000 + 0x200
    peek 0x03000000 + 0x200
    await 2
    peek 0x03000000 + 0x200
    signal 2
    await 3
    peek 0x03000000 + 0x200
    done
#endif
