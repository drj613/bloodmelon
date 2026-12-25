@ SPDX-License-Identifier: GPL-3.0-or-later
@ What the main loop programs share, on top of the remap start-up code in common.h.
@ r12 and r0 are scratch in every macro here.

#include "common.h"

#define IO           0x04000000
#define IRQS         0x04000200  /* IME +0x08, IE +0x10, IF +0x14 */
#define IRQ_VBLANK   (1 << 0)
#define IRQ_HBLANK   (1 << 1)
#define IRQ_VCOUNT   (1 << 2)
#define IRQ_TIMER0   (1 << 3)
#define IRQ_TIMER1   (1 << 4)
#define IRQ_RTC      (1 << 7)
#define IRQ_IPCSYNC  (1 << 16)

    .macro poke16 addr, value
    ldr r12, =\addr
    ldr r0, =\value
    strh r0, [r12]
    .endm

    .macro poke8 addr, value
    ldr r12, =\addr
    mov r0, #\value
    strb r0, [r12]
    .endm

    .macro peek16 addr
    ldr r12, =\addr
    ldrh r12, [r12]
    str r12, [r11]
    .endm

    .macro peek8 addr
    ldr r12, =\addr
    ldrb r12, [r12]
    str r12, [r11]
    .endm

    @ stops the CPU until an enabled interrupt is flagged; the ARM9 also needs IME
    .macro halt
#ifdef ARM9
    mov r12, #0
    mcr p15, 0, r12, c7, c0, 4
#else
    ldr r12, =IO + 0x301
    mov r0, #0x80
    strb r0, [r12]
#endif
    .endm

    @ halts, then returns the flags in r2 and acknowledges them
    .macro wake
    halt
    ldr r12, =IRQS + 0x14
    ldr r2, [r12]
    str r2, [r12]
    .endm

    @ no interrupt pending or enabled, then IME on
    .macro irqs enable
    poke IRQS + 0x10, 0
    poke IRQS + 0x14, 0xFFFFFFFF
    poke IRQS + 0x10, \enable
    poke IRQS + 0x08, 1
    .endm

    @ `done` halts the ARM9, which must not wake again
    .macro finish
    poke IRQS + 0x08, 0
    poke IRQS + 0x10, 0
    done
    .endm
