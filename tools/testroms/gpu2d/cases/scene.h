@ SPDX-License-Identifier: GPL-3.0-or-later
@ A scene for the programs that are looked at: both engines with four layers, mosaic,
@ windows, blending, extended palettes and 128 sprites, out of one pseudo-random
@ sequence. Included after gpu2d.h.
@
@ VRAM: A engine A's backgrounds, B its sprites, C and D engine B's. E engine A's
@ background palettes, F or G its sprite palettes, H and I engine B's.

#define VRAM_A_BG    0x06000000
#define VRAM_A_OBJ   0x06400000
#define VRAM_B_BG    0x06200000
#define VRAM_B_OBJ   0x06600000
#define PALETTES     0x05000000
#define OAM_A        0x07000000
#define OAM_B        0x07000400
#define LCDC_A       0x06800000
#define LCDC_E       0x06880000
#define LCDC_F       0x06890000
#define LCDC_G       0x06894000
#define LCDC_H       0x06898000
#define LCDC_I       0x068A0000
#define VRAMCNT_A    (VRAMCNT + 0)
#define VRAMCNT_E    (VRAMCNT + 4)
#define VRAMCNT_F    (VRAMCNT + 5)
#define VRAMCNT_G    (VRAMCNT + 6)
#define VRAMCNT_H    (VRAMCNT + 8)
#define VRAMCNT_I    (VRAMCNT + 9)
@ mode 5, 1D sprites, every layer and window, both extended palettes
#define SCENE_DISPCNT 0xC001FF15
#define FILL_AT      0x200          /* the fill routine's copy in ITCM */

    .macro both offset, value
    set16 IO + \offset, \value
    set16 ENGINE_B + \offset, \value
    .endm

    .macro dispcnt value
    poke IO, \value
    poke ENGINE_B, \value
    .endm

    .macro fill_random addr, words, seed
    ldr r0, =\addr
    ldr r1, =\words
    ldr r2, =\seed
    mov r3, #FILL_AT
    blx r3
    .endm

    @ waits until VCOUNT reads the value in reg
    .macro wait_line reg
    ldr r12, =VCOUNT_AT
9007:
    ldrh r0, [r12]
    cmp r0, \reg
    bne 9007b
    .endm

    @ everything the scene needs, with the engines on
    .macro set_scene
    set16 POWCNT1, ALL_ON
    ldr r0, =fill_random_code
    mov r1, #FILL_AT
    ldmia r0, {r2-r8}
    stmia r1, {r2-r8}
    set8 VRAMCNT_A + 0, 0x80        @ LCDC while they are written
    set8 VRAMCNT_A + 1, 0x80
    set8 VRAMCNT_A + 2, 0x80
    set8 VRAMCNT_A + 3, 0x80
    set8 VRAMCNT_E, 0x80
    set8 VRAMCNT_F, 0x80
    set8 VRAMCNT_G, 0x80
    set8 VRAMCNT_H, 0x80
    set8 VRAMCNT_I, 0x80
    fill_random LCDC_A, 0x4000, 0x13572468          @ A to D, 64 KB each
    fill_random LCDC_A + 0x20000, 0x4000, 0x24681357
    fill_random LCDC_A + 0x40000, 0x4000, 0x0BADF00D
    fill_random LCDC_A + 0x60000, 0x4000, 0x5EED5EED
    fill_random LCDC_E, 0x2000, 0x11223344
    fill_random LCDC_F, 0x1000, 0x55667788
    fill_random LCDC_G, 0x1000, 0x77665544
    fill_random LCDC_H, 0x2000, 0x99AABBCC
    fill_random LCDC_I, 0x1000, 0x42424242
    set8 VRAMCNT_A + 0, 0x81
    set8 VRAMCNT_A + 1, 0x82
    set8 VRAMCNT_A + 2, 0x84
    set8 VRAMCNT_A + 3, 0x84
    set8 VRAMCNT_E, 0x84
    set8 VRAMCNT_F, 0x85
    set8 VRAMCNT_G, 0x00
    set8 VRAMCNT_H, 0x82
    set8 VRAMCNT_I, 0x83
    @ all but the word at 0x200, where a store says that an `expect` failed
    fill_random PALETTES, 0x80, 0x31415926
    fill_random PALETTES + 0x204, 0x17F, 0x58979323
    set16 PALETTES + 0x202, 0x56B5
    fill_random OAM_A, 0x200, 0x27182818
    both 0x08, 0x0041               @ BG0: mosaic
    both 0x0A, 0x46C6               @ BG1: 512x256, 256 colours, mosaic
    both 0x0C, 0x41C4               @ BG2: a bitmap, mosaic
    both 0x0E, 0x4845               @ BG3: affine with 16-bit entries, mosaic
    both 0x10, 3                    @ scrolls
    both 0x12, 9
    both 0x14, 500
    both 0x16, 30
    both 0x20, 0x00F0               @ BG2 and BG3 parameters and reference points
    both 0x22, 0x0030
    both 0x24, 0xFFD0
    both 0x26, 0x0110
    both 0x28, 0x1000
    both 0x2C, 0x2000
    both 0x30, 0x0180
    both 0x32, 0xFFF0
    both 0x34, 0x0020
    both 0x36, 0x00C0
    both 0x38, 0x3000
    both 0x3C, 0x0800
    both 0x40, 0x2090               @ windows
    both 0x42, 0x60F0
    both 0x44, 0x1080
    both 0x46, 0x40C0
    both 0x48, 0x3F2D               @ WININ and WINOUT
    both 0x4A, 0x1B3F
    both 0x4C, 0x0000               @ MOSAIC
    both 0x50, 0x3F41               @ blending
    both 0x52, 0x0C08
    both 0x54, 0x0006
    dispcnt SCENE_DISPCNT
    .endm

    @ the code `set_scene` copies; position independent
    .macro fill_code
fill_random_code:
1:  eor r2, r2, r2, lsl #13
    eor r2, r2, r2, lsr #17
    eor r2, r2, r2, lsl #5
    str r2, [r0], #4
    subs r1, r1, #1
    bne 1b
    bx lr
    .ltorg
    .endm
