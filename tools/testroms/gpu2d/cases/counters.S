@ SPDX-License-Identifier: GPL-3.0-or-later
@ What moves in the 2D engines from line to line: windows, mosaic and affine counters,
@ the DISPCNT delays, with registers written, engines switched off and VCOUNT moved in
@ the middle of a frame. The VRAM views are asked for on the way, with VRAM written
@ under them.
@ frames: 40

#include "common.h"
#include "gpu2d.h"

@ mode 2 with four backgrounds, sprites, the three windows and both extended palettes
#define DISPCNT_ON 0xC001FF02

#ifdef ARM9
    .macro both offset, value
    set16 IO + \offset, \value
    set16 ENGINE_B + \offset, \value
    .endm

    .macro dispcnt value
    poke IO, \value
    poke ENGINE_B, \value
    .endm

    @ changes what the BG and sprite views of both engines show
    .macro write_vram value
    set16 0x06000000, \value
    set16 0x06200000, \value
    set16 0x06400000, \value
    set16 0x06600000, \value
    .endm

    @ the same for the extended palettes, whose banks go to LCDC for the writes
    .macro write_palettes value
    poke8 VRAMCNT + 4, 0x80
    poke8 VRAMCNT + 5, 0x80
    poke8 VRAMCNT + 8, 0x80
    poke8 VRAMCNT + 9, 0x80
    set16 0x06880000, \value
    set16 0x06890000, \value
    set16 0x06898000, \value
    set16 0x068A0000, \value
    poke8 VRAMCNT + 4, 0x84
    poke8 VRAMCNT + 5, 0x85
    poke8 VRAMCNT + 8, 0x82
    poke8 VRAMCNT + 9, 0x83
    .endm

    .macro poke8 addr, value
    set8 \addr, \value
    .endm

    @ both windows' columns; the first column is the high byte
    .macro columns win0, win1
    both 0x40, \win0
    both 0x42, \win1
    .endm

    .macro rows win0, win1
    both 0x44, \win0
    both 0x46, \win1
    .endm

main9:
    set16 POWCNT1, ALL_ON
    poke8 VRAMCNT + 0, 0x81
    poke8 VRAMCNT + 1, 0x82
    poke8 VRAMCNT + 2, 0x84
    poke8 VRAMCNT + 3, 0x84
    write_palettes 0x1111
    dispcnt DISPCNT_ON
    both 0x0C, 0x0040               @ BG2CNT and BG3CNT: mosaic
    both 0x0E, 0x0040
    both 0x4C, 0xFFFF               @ MOSAIC: every size 15
    both 0x22, 0x0010               @ BG2PB and PD, BG3PB and PD
    both 0x26, 0x0100
    both 0x32, 0xFFF0
    both 0x36, 0x0123
    both 0x28, 0x1000               @ reference points
    both 0x2C, 0x2000
    both 0x38, 0x3000
    both 0x3C, 0x4000
    columns 0x2090, 0x9020
    rows 0x0080, 0x40C0
    both 0x48, 0x3F21               @ WININ and WINOUT
    both 0x4A, 0x1208
    at_line 10
    snap

    at_line 5
    write_vram 0x2222
    at_line 30
    both 0x4C, 0x2222               @ sizes lowered below the counters
    at_line 40
    snap

    at_line 20
    both 0x4C, 0x5555
    at_line 100
    snap

    at_line 50
    dispcnt DISPCNT_ON - 0x1000     @ no sprites: the sprite mosaic row stands
    at_line 60
    snap
    dispcnt DISPCNT_ON
    both 0x4C, 0x7777

    at_line 50
    both 0x28, 0x0050               @ reference points in the middle of a frame
    both 0x2A, 0x0001
    poke IO + 0x3C, 0x08000000
    poke ENGINE_B + 0x3C, 0xF7FFFFFF
    at_line 53
    snap

    at_line 40
    both 0x0C, 0x0000               @ BG2 without mosaic, BG3 with
    at_line 45
    snap
    both 0x0C, 0x0040

    @ layers off apply at once, on after two lines
    at_line 60
    dispcnt DISPCNT_ON - 0x1F00
    snap
    at_line 60
    dispcnt DISPCNT_ON
    snap
    dispcnt DISPCNT_ON - 0x1F00
    at_line 60
    dispcnt DISPCNT_ON
    at_line 61
    snap

    @ forced blank: no background view is looked at, the sprite views still are
    at_line 70
    dispcnt DISPCNT_ON + 0x80
    at_line 72
    write_vram 0x3333
    write_palettes 0x3333
    at_line 75
    snap
    at_line 80
    write_vram 0x4444
    dispcnt DISPCNT_ON
    at_line 90
    write_vram 0x5555
    snap

    @ engines off and on again in the middle of a frame
    at_line 40
    set16 POWCNT1, ALL_ON - ENGINE_A_ON - ENGINE_B_ON
    at_line 45
    write_vram 0x6666
    write_palettes 0x6666
    both 0x4C, 0x1111
    at_line 60
    set16 POWCNT1, ALL_ON
    at_line 80
    snap
    at_line 40
    set16 POWCNT1, ALL_ON - ENGINE_B_ON
    write_vram 0x7777
    at_line 50
    snap
    set16 POWCNT1, ALL_ON - ENGINE_A_ON
    at_line 30
    write_vram 0x1234
    at_line 50
    snap
    set16 POWCNT1, ALL_ON

    @ windows whose top is below their bottom
    rows 0x961E, 0x1E96
    at_line 20
    snap
    at_line 100
    snap
    at_line 170
    snap

    @ the columns the hardware tells apart: X1 = X2, X1 = 0, X2 = 0, both 255
    rows 0x00C8, 0x00C8
    at_line 5
    columns 0x6400, 0x0064          @ 100 to 0, 0 to 100
    at_line 9
    snap
    at_line 5
    columns 0x0000, 0xFFFF
    at_line 9
    snap
    at_line 5
    columns 0xC80A, 0xFF00          @ wrapping, 255 to 0
    at_line 9
    snap
    at_line 5
    columns 0x0AC8, 0x00FF
    at_line 9
    snap
    at_line 5
    columns 0x8080, 0x6400
    at_line 9
    snap

    @ a window that DISPCNT leaves off keeps its column state
    at_line 5
    dispcnt DISPCNT_ON - 0x4000
    columns 0x6400, 0x0064
    at_line 9
    snap
    at_line 5
    dispcnt DISPCNT_ON - 0x2000
    columns 0x0064, 0x0064
    at_line 9
    snap
    at_line 5
    dispcnt DISPCNT_ON - 0x6000     @ the object window alone
    columns 0x6400, 0x6400
    at_line 9
    snap
    at_line 5
    dispcnt DISPCNT_ON + 0x80
    at_line 9
    snap
    dispcnt DISPCNT_ON

    @ a line that VCOUNT repeats or skips
    at_line 100
    set16 VCOUNT_AT, 190
    at_line 195
    snap
    at_line 10
    set16 VCOUNT_AT, 213
    at_line 217
    snap
    at_line 5
    set16 VCOUNT_AT, 260            @ the frame ends at 262 on its own
    past_line 5
    at_line 3
    at_line 20
    set16 VCOUNT_AT, 200            @ no line of the scheduler's first 192 is drawn now
    at_line 210
    snap
    at_line 195
    columns 0x0064, 0x6400
    write_vram 0x2468
    set16 VCOUNT_AT, 0              @ lines 0 to 60 after the scheduler's line 192
    past_line 195
    at_line 20
    snap

    @ a window that ends on the line VCOUNT counts to before a write takes it elsewhere
    rows 0x0065, 0x0065
    at_line 100
    set16 VCOUNT_AT, 150
    at_line 160
    snap

    @ counters also move in VBlank
    at_line 220
    snap
    at_line 100
    set16 VCOUNT_AT, 262
    done
#endif

#ifdef ARM7
main7:
    done
#endif
