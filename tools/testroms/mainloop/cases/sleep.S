@ SPDX-License-Identifier: GPL-3.0-or-later
@ Sleep mode, entered by HALTCNT with the LCD's events pending and timers running, and
@ ended in a later frame by the real time clock's interrupt. The timers stand still, the
@ pending events move, and no new frame starts on waking.

#include "mainloop.h"

#define VCOUNT_AT   IO + 6
#define TM0         IO + 0x100
#define TM1         IO + 0x104
#define RCNT        IO + 0x134
#define RTC         IO + 0x138
#define HALTCNT     IO + 0x301

    .macro show
    peek TM0
    peek IO + 4
    .endm

#ifdef ARM9
main9:
    poke TM0, 0x00820000            @ 256 cycles to a count
    poke16 IO + 4, 0x10             @ HBlank interrupt
    irqs IRQ_HBLANK
    signal 1
    mov r4, #40                     @ the sleep falls between two of these lines
1:  wake
    show
    subs r4, r4, #1
    bne 1b
    finish
#else
    @ sends the byte in r1 to the clock, low bit first
rtc_byte:
    ldr r2, =RTC
    mov r3, #8
1:  and r0, r1, #1
    orr r0, r0, #0x14               @ selected, writing, clock low
    strh r0, [r2]
    mov r0, #0x16                   @ clock high
    strh r0, [r2]
    mov r1, r1, lsr #1
    subs r3, r3, #1
    bne 1b
    bx lr
    .ltorg

    .macro rtc command, value
    poke16 RTC, 0x10                @ deselected
    poke16 RTC, 0x16                @ selected: a new transfer
    mov r1, #\command
    bl rtc_byte
    mov r1, #\value
    bl rtc_byte
    poke16 RTC, 0x10
    .endm

main7:
    await 1
    poke TM0, 0x00810000            @ 64 cycles to a count
    poke TM1, 0x00830000            @ 1024
    poke16 RCNT, 0x8100             @ the clock's interrupt line reaches the ARM7
    rtc 0x46, 0x01                  @ status register 2: interrupt at a selected frequency
    rtc 0x16, 0x01                  @ that frequency: 2 Hz
    poke IRQS + 0x08, 0
    poke IRQS + 0x14, 0xFFFFFFFF
    poke IRQS + 0x10, IRQ_RTC
    pool
    show
    peek TM1
    poke8 HALTCNT, 0xC0
    peek IRQS + 0x14
    show
    peek TM1
    poke16 IO + 4, 0x10
    poke IRQS + 0x14, 0xFFFFFFFF
    poke IRQS + 0x10, IRQ_HBLANK
    mov r4, #6
2:  wake
    show
    subs r4, r4, #1
    bne 2b
    poke IRQS + 0x10, 0
    done
#endif
