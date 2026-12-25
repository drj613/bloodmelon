@ SPDX-License-Identifier: GPL-3.0-or-later
@ Display capture writes lines into VRAM, which the ARM9 and a DMA channel then read: a
@ frame copied from another bank to the last 32 KiB and on round to the start, then
@ engine A's output as a 128 x 128 picture and as a 256 x 64 one.

#include "../../mainloop/cases/mainloop.h"

#define VRAMCNT    (IO + 0x240)
#define CAPTURE    (IO + 0x64)
#define DMA3       (IO + 0xD4)
#define LCDC_A     0x06800000
#define LCDC_B     0x06820000
#define LCDC_D     0x06860000
@ to bank B at 0x18000, 256 x 192, the bank that DISPCNT names
#define FROM_VRAM  (0x80000000 | (1 << 29) | (3 << 20) | (3 << 18) | (1 << 16))
@ to bank D at 0x8000, 128 x 128, engine A's output
#define FROM_2D    (0x80000000 | (1 << 18) | (3 << 16))
@ to bank D at 0, 256 x 64
#define SHORT      (0x80000000 | (1 << 20) | (3 << 16))

    .macro report addr
    ldr r12, =\addr
    ldr r12, [r12]
    str r12, [r11]
    .endm

    @ starts a capture and halts until the VBlank that ends it
    .macro capture control
    poke CAPTURE, \control
1:  wake
    ldr r12, =CAPTURE
    ldr r0, [r12]
    tst r0, #0x80000000
    bne 1b
    .endm

#ifdef ARM9
main9:
    poke (IO + 0x304), 0x820F
    poke8 VRAMCNT, 0x80
    poke8 VRAMCNT + 1, 0x80
    poke8 VRAMCNT + 3, 0x80
    ldr r0, =LCDC_A                     @ a pattern that differs from pixel to pixel
    ldr r1, =0x80018000
    ldr r2, =0x00030005
    ldr r3, =0x3FF
1:  str r1, [r0], #4
    add r1, r1, r2
    subs r3, r3, #1
    bne 1b
    ldr r0, =DMA3                       @ the block again and again, a word short of 4 KiB
    ldr r1, =LCDC_A
    ldr r2, =LCDC_A + 0xFFC
    ldr r3, =0x84005C00
    stmia r0, {r1-r3}
    nop
    nop
    poke16 IO + 4, 0x08                 @ VBlank interrupt
    irqs IRQ_VBLANK
    poke IO, 0                          @ source B is bank A

    capture FROM_VRAM
    report LCDC_B + 0x18000             @ line 0
    report LCDC_B + 0x1FFFC
    report LCDC_B                       @ line 64
    report LCDC_B + 0xFFFC
    report LCDC_B + 0x10000             @ after the last line
    ldr r0, =DMA3
    ldr r1, =LCDC_B + 0x8000
    ldr r2, =VICTIM
    ldr r3, =0x84000100
    stmia r0, {r1-r3}
    nop
    nop
    report VICTIM + 0x3FC

    capture FROM_2D
    report LCDC_D + 0x7FFC
    report LCDC_D + 0x8000
    report LCDC_D + 0x80FC
    report LCDC_D + 0xFFFC
    report LCDC_D + 0x10000

    capture SHORT
    report LCDC_D
    report LCDC_D + 0x7FFC
    finish
#else
main7:
    done
#endif
