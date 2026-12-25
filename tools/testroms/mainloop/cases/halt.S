@ SPDX-License-Identifier: GPL-3.0-or-later
@ Halt and wake. The ARM7 halts by HALTCNT and wakes on any enabled flag, whatever IME
@ says. The ARM9 halts by CP15 and wakes only with IME on.

#include "mainloop.h"

#define TIMER0   IO + 0x100
#define IPCSYNC  IO + 0x180
@ overflows after 4096 cycles, with an interrupt
#define SOON     0x00C0F000

    .macro delay n
    ldr r1, =\n
9:  subs r1, r1, #1
    bne 9b
    .endm

    .macro report
    peek IRQS + 0x14
    peek TIMER0
    poke TIMER0, 0
    poke IRQS + 0x14, 0xFFFFFFFF
    .endm

#ifdef ARM9
main9:
    irqs IRQ_TIMER0
    poke TIMER0, SOON
    halt
    report
    poke TIMER0, SOON               @ flagged before the halt: it still ends the turn
    delay 5000
    halt
    report
    await 1
    delay 2000
    poke16 IPCSYNC, 0x2300          @ the interrupt that wakes the ARM7
    pool
    poke IRQS + 0x08, 0             @ IME off: the flag does not wake this CPU
    poke TIMER0, SOON
    delay 5000
    ldr r12, =0x600D0009
    str r12, [r11, #0x3FC]
    halt
    tell r12                        @ never reached
9001:
    b 9001b
#else
main7:
    poke IRQS + 0x08, 0
    poke IRQS + 0x14, 0xFFFFFFFF
    poke IRQS + 0x10, IRQ_TIMER0
    poke TIMER0, SOON
    halt
    report
    poke TIMER0, SOON
    delay 3000
    halt
    report
    poke IRQS + 0x08, 1
    poke TIMER0, SOON
    halt
    report
    pool
    poke IRQS + 0x08, 0
    poke16 IPCSYNC, 0x4000
    poke IRQS + 0x10, IRQ_IPCSYNC
    signal 1
    halt
    peek IRQS + 0x14
    peek IPCSYNC
    poke IRQS + 0x10, 0
    done
#endif
