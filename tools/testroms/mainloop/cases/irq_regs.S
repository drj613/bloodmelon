@ SPDX-License-Identifier: GPL-3.0-or-later
@ IME, IE and IF of both CPUs read and written in every width at every offset. Timer
@ overflows and the other CPU's IPCSYNC set the flags.

#include "mainloop.h"

#define TIMERS   IO + 0x100
#define IPCSYNC  IO + 0x180

    .macro show_at base
    peek \base
    peek16 \base
    peek16 \base + 2
    peek8 \base
    peek8 \base + 1
    peek8 \base + 2
    peek8 \base + 3
    .endm

show:
    show_at IRQS + 0x08
    show_at IRQS + 0x10
    show_at IRQS + 0x14
    bx lr
    .ltorg

    @ flags of the four timers: each overflows at once, then stops
raise_timers:
    poke TIMERS, 0x00C0FFFF
    poke TIMERS + 4, 0x00C0FFFF
    poke TIMERS + 8, 0x00C0FFFF
    poke TIMERS + 12, 0x00C0FFFF
    peek TIMERS + 12                @ timer 3 while it runs
    poke TIMERS, 0
    poke TIMERS + 4, 0
    poke TIMERS + 8, 0
    poke TIMERS + 12, 0
    bx lr
    .ltorg

    @ writes by every width; each CPU ignores some of them
registers:
    push {lr}
    poke IRQS + 0x08, 0xFFFFFFFF    @ IME takes bit 0
    bl show
    poke16 IRQS + 0x08, 0xFFFE
    bl show
    poke8 IRQS + 0x08, 0x03
    poke8 IRQS + 0x09, 0x00
    poke16 IRQS + 0x0A, 0           @ only the low half holds IME
    poke8 IRQS + 0x0B, 0
    bl show
    poke IRQS + 0x10, 0x00205A78
    bl show
    poke16 IRQS + 0x10, 0x0F5A
    bl show
    poke16 IRQS + 0x12, 0x0015
    bl show
    poke8 IRQS + 0x10, 0xFF
    poke8 IRQS + 0x11, 0xFF
    poke8 IRQS + 0x12, 0xFF
    poke8 IRQS + 0x13, 0xFF
    bl show
    pool
    bl raise_timers
    bl show
    poke8 IRQS + 0x14, 0xFF
    poke8 IRQS + 0x15, 0xFF
    poke8 IRQS + 0x16, 0xFF
    poke8 IRQS + 0x17, 0xFF
    bl show
    poke16 IRQS + 0x14, IRQ_TIMER0  @ the ARM9 acknowledges, the ARM7 does not
    bl show
    poke IRQS + 0x14, IRQ_TIMER1
    bl show
    poke16 IRQS + 0x14, 0xFFFF
    bl show
    pop {lr}
    bx lr
    .ltorg

    @ the IPCSYNC flag is bit 16, in the upper halves
upper:
    push {lr}
    bl show
    poke16 IRQS + 0x14, 0xFFFF
    bl show
    poke16 IRQS + 0x16, 0x0001
    bl show
    pop {lr}
    bx lr
    .ltorg

#ifdef ARM9
main9:
    poke IRQS + 0x08, 0
    poke IRQS + 0x14, 0xFFFFFFFF
    bl registers
    poke16 IPCSYNC, 0x4000          @ takes the ARM7's interrupt
    signal 1
    await 1
    bl upper
    poke16 IPCSYNC, 0x6000          @ sends one back
    signal 2
    poke IRQS + 0x10, 0
    finish
#else
main7:
    poke IRQS + 0x14, 0xFFFFFFFF
    bl registers
    poke16 IPCSYNC, 0x4000
    await 1
    poke16 IPCSYNC, 0x6000
    signal 1
    await 2
    bl upper
    poke IRQS + 0x10, 0
    done
#endif
