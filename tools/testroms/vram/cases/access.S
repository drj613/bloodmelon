@ SPDX-License-Identifier: GPL-3.0-or-later
@ Palette, OAM, VRAM and the bank registers, read and written by both CPUs and their DMA
@ channels in every width. The replay compares every value read and, after each frame,
@ the memory itself.

#include "../../mainloop/cases/mainloop.h"

#define VRAMCNT    (IO + 0x240)
#define POWCNT1    (IO + 0x304)
#define DMA3       (IO + 0xD4)
#define LCDC_A     0x06800000
#define LCDC_B     0x06820000
#define SLOT       0x06020000           /* the ARM7's second; its first is the report port */
#define DATA       VICTIM

    .macro report op, addr
    ldr r12, =\addr
    \op r12, [r12]
    str r12, [r11]
    .endm

    @ a word, a halfword and a byte, all read back in each width, some unaligned
    .macro widths base
    ldr r4, =\base
    ldr r0, =0x89ABCDEF
    str r0, [r4]
    str r0, [r4, #9]
    ldr r0, =0x1357
    strh r0, [r4, #6]
    strh r0, [r4, #13]
    mov r0, #0x24
    strb r0, [r4, #1]
    strb r0, [r4, #16]
    report ldr, \base
    report ldr, \base + 4
    report ldr, \base + 8
    report ldr, \base + 12
    report ldr, \base + 16
    report ldr, \base + 1
    report ldrh, \base + 6
    report ldrb, \base + 1
    report ldrb, \base + 3
    .endm

    @ an immediate transfer
    .macro dma source, dest, control
    ldr r0, =DMA3
    ldr r1, =\source
    ldr r2, =\dest
    ldr r3, =\control
    stmia r0, {r1-r3}
    nop
    nop
    .endm

    .macro fill_data
    ldr r0, =DATA
    ldr r1, =0x01020304
    ldr r2, =0x10305070
    mov r3, #16
1:  str r1, [r0], #4
    add r1, r1, r2
    subs r3, r3, #1
    bne 1b
    .endm

#ifdef ARM9
main9:
    poke POWCNT1, 0x820F
    fill_data

    poke8 VRAMCNT, 0x80                 @ A at its LCDC address
    widths LCDC_A + 0x1000
    widths 0x05000100                   @ palettes and OAM, engine A then B
    widths 0x05000500
    widths 0x07000100
    widths 0x07000500

    poke POWCNT1, 0x820D                @ engine A off
    widths 0x05000140
    widths 0x07000140
    report ldr, 0x05000100
    report ldr, 0x07000100
    report ldr, 0x05000500
    poke POWCNT1, 0x800F                @ engine B off
    widths 0x05000540
    widths 0x07000540
    report ldr, 0x05000500
    report ldr, 0x07000500
    report ldr, 0x05000100
    poke8 VRAMCNT + 2, 0x84             @ C as engine B's background
    widths 0x06200000
    poke POWCNT1, 0x820F
    report ldr, 0x05000140
    report ldr, 0x05000540

    @ two banks in one place: reads take both, writes reach both
    poke8 VRAMCNT + 1, 0x80
    poke LCDC_A + 0x2000, 0x0F0F0F0F
    poke LCDC_B + 0x2000, 0x70707070
    poke8 VRAMCNT, 0x81
    poke8 VRAMCNT + 1, 0x81
    holds 0x06002000, 0x7F7F7F7F
    poke 0x06002004, 0x12345678
    poke8 VRAMCNT, 0x80
    poke8 VRAMCNT + 1, 0x80
    holds LCDC_A + 0x2004, 0x12345678
    holds LCDC_B + 0x2004, 0x12345678
    holds 0x06002000, 0

    @ the registers in every width; WRAMCNT sits among them
    poke VRAMCNT, 0x90888280
    report ldr, VRAMCNT
    report ldrh, VRAMCNT + 2
    report ldrb, VRAMCNT + 3
    poke VRAMCNT + 4, 0x03818184
    report ldr, VRAMCNT + 4
    report ldrb, VRAMCNT + 7
    poke16 VRAMCNT + 6, 0x0182
    report ldr, VRAMCNT + 4
    poke 0x03000000, 0xFEEDF00D         @ shared WRAM as WRAMCNT = 1 leaves it
    report ldr, 0x03004000
    poke16 VRAMCNT + 8, 0x8281
    report ldrh, VRAMCNT + 8
    report ldr, VRAMCNT + 8
    poke8 VRAMCNT + 7, 0
    report ldr, 0x03004000

    @ the places the registers above give, then E, H and I back in LCDC space
    widths LCDC_A + 0x1100
    widths 0x06400000
    widths 0x06600000
    poke8 VRAMCNT + 4, 0x80
    poke16 VRAMCNT + 8, 0x8080
    widths 0x06880000
    widths 0x06898000
    widths 0x068A0000

    poke8 VRAMCNT, 0x80
    dma DATA, LCDC_A + 0x3000, 0x84000008
    dma LCDC_A + 0x3000, 0x05000180, 0x80000006
    dma LCDC_A + 0x3002, 0x07000180, 0x84000002
    dma 0x05000180, DATA + 0x100, 0x84000003
    dma 0x07000182, DATA + 0x110, 0x80000003
    dma LCDC_A + 0x3010, DATA + 0x120, 0x84000002
    dma DATA + 4, 0x05000581, 0x80000004
    report ldr, DATA + 0x100
    report ldr, DATA + 0x108
    report ldr, DATA + 0x120

    poke8 VRAMCNT + 2, 0x8A             @ C to the ARM7
    signal 1
    await 1
    report ldr, 0x05000100
    poke8 VRAMCNT + 2, 0x80
    report ldr, 0x06840040
    report ldr, 0x06840048
    done
#else
main7:
    fill_data
    await 1
    report ldrb, VRAMCNT                @ VRAMSTAT
    report ldrb, VRAMCNT + 1            @ WRAMCNT
    report ldrh, VRAMCNT
    report ldr, VRAMCNT
    widths SLOT + 0x40
    ldr r4, =VRAMCNT                    @ no register here takes a write
    mov r0, #0
    str r0, [r4]
    strb r0, [r4, #1]
    report ldr, 0x05000100              @ no palette and no OAM
    report ldrh, 0x07000100
    poke 0x05000100, 0x5A5A5A5A
    poke 0x07000100, 0x5A5A5A5A
    dma DATA, SLOT + 0x80, 0x84000004
    dma SLOT + 0x40, DATA + 0x140, 0x80000005
    dma SLOT + 0x80, DATA + 0x150, 0x84000002
    report ldr, DATA + 0x140
    report ldr, DATA + 0x150
    signal 1
    done
#endif
