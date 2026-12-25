@ SPDX-License-Identifier: GPL-3.0-or-later
@ Display capture copies bank A to bank D while a VCOUNT write moves the frame from line 32
@ to 48. The picture's lines follow VCOUNT, so those between stay as they were.

#include "../../mainloop/cases/mainloop.h"

#define VRAMCNT    (IO + 0x240)
#define CAPTURE    (IO + 0x64)
#define VCOUNT_AT  (IO + 6)
#define LCDC_A     0x06800000
#define LCDC_D     0x06860000
@ to bank D at 0, 256 x 64, the bank that DISPCNT names
#define FROM_VRAM  (0x80000000 | (1 << 29) | (1 << 20) | (3 << 16))

    .macro report addr
    ldr r12, =\addr
    ldr r12, [r12]
    str r12, [r11]
    .endm

#ifdef ARM9
main9:
    poke (IO + 0x304), 0x820F
    poke8 VRAMCNT, 0x80
    poke8 VRAMCNT + 3, 0x80
    ldr r0, =LCDC_A                     @ 64 lines, no two pixel pairs alike
    ldr r1, =0x80018000
    ldr r2, =0x00030005
    ldr r3, =0x2000
1:  str r1, [r0], #4
    add r1, r1, r2
    subs r3, r3, #1
    bne 1b
    poke16 IO + 4, 0x08                 @ VBlank interrupt
    irqs IRQ_VBLANK
    poke IO, 0
    poke CAPTURE, FROM_VRAM
    wake
    ldr r0, =VCOUNT_AT
1:  ldrh r1, [r0]
    cmp r1, #32
    bne 1b
    mov r1, #48
    strh r1, [r0]                       @ taken when the next line starts
    wake
    report LCDC_D + 0x4000              @ line 32
    report LCDC_D + 0x4200              @ line 33, not written
    report LCDC_D + 0x5E00              @ line 47, not written
    report LCDC_D + 0x6000              @ line 48
    report LCDC_D + 0x7FFC
    finish
#else
main7:
    done
#endif
