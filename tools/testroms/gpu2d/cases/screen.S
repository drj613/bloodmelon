@ SPDX-License-Identifier: GPL-3.0-or-later
@ What becomes of a composed line: master brightness at every step, the display modes of
@ both engines, the screens swapped, switched off and on, and rows of the framebuffers that
@ a frame leaves as they were because VCOUNT jumps. The backdrop changes on the way, so a
@ row from the wrong frame shows.
@ frames: 34

#include "common.h"
#include "gpu2d.h"
#include "scene.h"

#define BRIGHT_UP    0x4000
#define BRIGHT_DOWN  0x8000
@ display modes of engine A in DISPCNT: off, the layers, a VRAM bank, the display FIFO
#define MODE_OFF     0x00000000
#define MODE_LAYERS  0x00010000
#define MODE_VRAM_A  0x00020000
#define MODE_FIFO    0x00030000
#define SCENE        (SCENE_DISPCNT - MODE_LAYERS)

#ifdef ARM9
    .macro next_frame
    past_line 200
    at_line 200
    .endm

    @ writes (mode + line & 31) to the register at addr at each line of the picture
    .macro brightness a, b
    mov r4, #0
9100:
    wait_line r4
    and r5, r4, #31
    add r6, r5, #\a
    ldr r7, =IO + 0x6C
    strh r6, [r7]
    add r6, r5, #\b
    ldr r7, =ENGINE_B + 0x6C
    strh r6, [r7]
    add r4, r4, #1
    cmp r4, #192
    blt 9100b
    .endm

    .macro backdrop colour
    set16 PALETTES, \colour
    set16 PALETTES + 0x400, \colour
    .endm

main9:
    set_scene
    next_frame

    next_frame                      @ every step, up on A and down on B, then the reverse
    brightness BRIGHT_UP, BRIGHT_DOWN
    next_frame
    brightness BRIGHT_DOWN, BRIGHT_UP
    next_frame                      @ mode 0 changes nothing, mode 3 is no mode
    brightness 0, 0xC000

    next_frame                      @ each display mode of A, 48 lines, with B off in turn
    set16 IO + 0x6C, BRIGHT_UP + 6
    set16 ENGINE_B + 0x6C, BRIGHT_DOWN + 6
    poke IO, SCENE + MODE_OFF
    at_line 48
    poke IO, SCENE + MODE_VRAM_A    @ bank A is not at LCDC: black
    poke ENGINE_B, SCENE_DISPCNT - MODE_LAYERS
    at_line 72
    set8 VRAMCNT_A, 0x80            @ now it is, and engine A's backgrounds read nothing
    at_line 96
    set8 VRAMCNT_A, 0x81
    poke ENGINE_B, SCENE_DISPCNT
    poke IO, SCENE + MODE_FIFO      @ a FIFO nothing writes
    at_line 144
    poke IO, SCENE + MODE_LAYERS

    next_frame                      @ each bank that mode 2 can show
    set8 VRAMCNT_A, 0x80
    set8 VRAMCNT_A + 1, 0x80
    set8 VRAMCNT_A + 2, 0x80
    set8 VRAMCNT_A + 3, 0x80
    poke IO, SCENE + MODE_VRAM_A
    at_line 48
    poke IO, SCENE + MODE_VRAM_A + 0x40000
    at_line 96
    poke IO, SCENE + MODE_VRAM_A + 0x80000
    at_line 144
    poke IO, SCENE + MODE_VRAM_A + 0xC0000
    next_frame
    set8 VRAMCNT_A, 0x81
    set8 VRAMCNT_A + 1, 0x82
    set8 VRAMCNT_A + 2, 0x84
    set8 VRAMCNT_A + 3, 0x84
    dispcnt SCENE_DISPCNT
    both 0x6C, 0

    mov r8, #0                      @ screens swapped every 16 lines, engines off and on
2:  next_frame
    backdrop 0x001F
    mov r4, #0
1:  wait_line r4
    add r5, r4, r8, lsl #3
    and r5, r5, #0x30
    ldr r6, =ALL_ON
    cmp r5, #0x10
    biceq r6, r6, #SCREEN_SWAP
    cmp r5, #0x20
    biceq r6, r6, #ENGINE_A_ON
    cmp r5, #0x30
    biceq r6, r6, #ENGINE_B_ON
    ldr r7, =POWCNT1
    strh r6, [r7]
    add r4, r4, #8
    cmp r4, #192
    blt 1b
    add r8, r8, #1
    cmp r8, #4
    blt 2b

    next_frame                      @ the LCDs off: the frame that starts so is black
    set16 POWCNT1, ALL_ON - 1
    next_frame                      @ and on again in the middle of one, to no effect
    at_line 60
    set16 POWCNT1, ALL_ON
    next_frame                      @ off in mid-frame, to no effect either
    at_line 60
    set16 POWCNT1, ALL_ON - 1
    next_frame
    set16 POWCNT1, ALL_ON
    next_frame

    next_frame                      @ VCOUNT past 191: the rows below stay two frames old
    backdrop 0x03E0
    at_line 90
    set16 VCOUNT_AT, 200
    next_frame
    backdrop 0x7C00
    at_line 100
    set16 VCOUNT_AT, 191            @ one more line, then none
    next_frame
    backdrop 0x7FFF
    at_line 120
    set16 VCOUNT_AT, 215            @ the 3D engine's line, early
    past_line 215
    next_frame
    backdrop 0x0000
    at_line 150
    set16 VCOUNT_AT, 0              @ lines 0 to 40 are composed again, into rows 151 on
    past_line 150
    next_frame
    backdrop 0x1234
    at_line 80
    set16 VCOUNT_AT, 511            @ the frame ends before line 191
    next_frame
    backdrop 0x4321
    at_line 40
    set16 VCOUNT_AT, 511
    next_frame
    next_frame
    next_frame
    done

    fill_code
#endif

#ifdef ARM7
main7:
    done
#endif
