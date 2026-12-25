@ SPDX-License-Identifier: GPL-3.0-or-later
@ DISPSTAT, VCOUNT and DISPCAPCNT in every width: what a write keeps, when a VCOUNT write
@ takes effect, and the capture bit that the next frame's VBlank clears.

#include "mainloop.h"

#define DISPSTAT    IO + 4
#define VCOUNT_AT   IO + 6
#define CAPTURE     IO + 0x64

    .macro show_lcd
    peek DISPSTAT
    peek16 DISPSTAT
    peek16 VCOUNT_AT
    peek8 DISPSTAT
    peek8 DISPSTAT + 1
    peek8 VCOUNT_AT
    peek8 VCOUNT_AT + 1
    .endm

    .macro show_capture
    peek CAPTURE
    peek16 CAPTURE
    peek16 CAPTURE + 2
    peek8 CAPTURE
    peek8 CAPTURE + 1
    peek8 CAPTURE + 2
    peek8 CAPTURE + 3
    .endm

    @ halts until the next HBlank
next_hblank:
    push {lr}
1:  wake
    tst r2, #IRQ_HBLANK
    beq 1b
    pop {lr}
    bx lr

next_vblank:
    push {lr}
1:  wake
    tst r2, #IRQ_VBLANK
    beq 1b
    pop {lr}
    bx lr

    @ every DISPSTAT bit by every width, then the line written by every width
registers:
    push {lr}
    poke16 DISPSTAT, 0xFFFF         @ the flags, bits 0 to 2 and 6, do not change
    show_lcd
    poke16 DISPSTAT, 0x0040
    show_lcd
    poke8 DISPSTAT, 0xFF
    show_lcd
    poke8 DISPSTAT + 1, 0x12
    show_lcd
    pool
    poke DISPSTAT, (100 << 16) | (101 << 8) | 0x38
    show_lcd                        @ the line has not changed yet
    irqs IRQ_VBLANK | IRQ_HBLANK
    bl next_hblank
    show_lcd
    bl next_hblank
    show_lcd                        @ line 100
    poke16 VCOUNT_AT, 0xFF78        @ only bits 0 to 8 are taken: line 376
    bl next_hblank
    show_lcd
    bl next_hblank
    show_lcd
    poke8 VCOUNT_AT, 0x40           @ each byte keeps the other of the last write
    bl next_hblank
    show_lcd
    bl next_hblank
    show_lcd
    poke8 VCOUNT_AT + 1, 0
    bl next_hblank
    show_lcd
    bl next_hblank
    show_lcd
    pop {lr}
    bx lr
    .ltorg

#ifdef ARM9
main9:
    bl registers                    @ frame 0, then near line 70
    poke CAPTURE, 0xFFFFFFFF        @ bit 31: the capture starts with the next frame
    show_capture
    poke CAPTURE, 0
    show_capture
    poke16 CAPTURE, 0xFFFF
    show_capture
    poke16 CAPTURE + 2, 0xFFFF
    show_capture
    pool
    poke CAPTURE, 0
    poke8 CAPTURE, 0xFF
    poke8 CAPTURE + 1, 0xFF
    show_capture
    poke8 CAPTURE + 2, 0xFF
    poke8 CAPTURE + 3, 0xFF
    show_capture
    irqs IRQ_VBLANK
    bl next_vblank
    show_capture                    @ set: this frame's capture never started
    bl next_vblank
    show_capture                    @ clear
    poke CAPTURE, 1 << 25           @ the FIFO as a source the capture does not take
    pool
    poke IRQS + 0x08, 0
    signal 1
    await 1
    finish
#else
main7:
    await 1
    bl registers
    show_capture                    @ the ARM7 has no DISPCAPCNT
    poke CAPTURE, 0xFFFFFFFF
    show_capture
    signal 1
    poke IRQS + 0x10, 0
    done
#endif
