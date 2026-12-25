@ SPDX-License-Identifier: GPL-3.0-or-later
@ Both CPUs run code from VRAM and write over it: the ARM9 from a bank at its LCDC
@ address and as background memory, the ARM7 from bank C and then bank D.

#include "../../mainloop/cases/mainloop.h"

#define VRAMCNT    (IO + 0x240)
#define LCDC_A     0x06800000
#define LCDC_C     0x06840000
#define LCDC_D     0x06860000
#define BG_A       0x06000000
#define SLOT       0x06020000           /* the ARM7's second; its first is the report port */

    .macro thumb_routine addr, k
    ldr r0, =\addr
    ldr r1, =(THUMB_BX_LR << 16) | (THUMB_MOV_R0 + \k)
    str r1, [r0]
    .endm

#ifdef ARM9
main9:
    poke8 VRAMCNT, 0x80
    routine LCDC_A, 0x31
    thumb_routine LCDC_A + 0x100, 0x32
    run LCDC_A, 0x31
    run LCDC_A + 0x101, 0x32
    poke8 VRAMCNT, 0x81                 @ the same bank as background memory
    run BG_A, 0x31
    run BG_A + 0x101, 0x32
    routine BG_A, 0x33                  @ over code that has just run
    run BG_A, 0x33
    poke8 VRAMCNT + 2, 0x80
    poke8 VRAMCNT + 3, 0x80
    routine LCDC_C, 0x41
    routine LCDC_D, 0x51
    poke8 VRAMCNT + 2, 0x8A             @ bank C to the ARM7
    signal 1
    await 1
    poke8 VRAMCNT + 2, 0x80
    run LCDC_C, 0x43                    @ as the ARM7 left it
    poke8 VRAMCNT + 3, 0x8A             @ bank D to the ARM7, in the same place
    signal 2
    await 2
    done
#else
main7:
    await 1
    ldr r1, =VRAMCNT
    ldrb r0, [r1]                       @ VRAMSTAT: bank C
    expect r0, 1
    run SLOT, 0x41
    routine SLOT, 0x43
    run SLOT, 0x43
    thumb_routine SLOT + 0x100, 0x44
    run SLOT + 0x101, 0x44
    signal 1
    await 2
    run SLOT, 0x51
    ldr r1, =VRAMCNT
    ldrb r0, [r1]
    expect r0, 2
    signal 2
    done
#endif
