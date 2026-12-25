@ SPDX-License-Identifier: GPL-3.0-or-later
@ Every register of both 2D engines written and read in each width, with the engines on
@ and off, by the ARM9, a DMA channel and (which reaches none of them) the ARM7. BG0HOFS
@ goes to the 3D engine as well, and the affine reference points take the sign of bit 27.
@ frames: 12

#include "common.h"
#include "gpu2d.h"

#define SOURCE   0x02200000
#define SINK     0x02201000
#define DMA3SAD  (IO + 0xD4)
#define DMA3DAD  (IO + 0xD8)
#define DMA3CNT  (IO + 0xDC)

#ifdef ARM9
    .macro next_random
    eor r4, r4, r4, lsl #13
    eor r4, r4, r4, lsr #17
    eor r4, r4, r4, lsl #5
    .endm

    @ writes each register of the engine at base in turn. Not DISPSTAT and VCOUNT, the
    @ LCD's, nor DISP3DCNT and DISPCAPCNT.
    .macro write_all base, store, step
    ldr r6, =\base
    mov r5, #0
9100:
    cmp r5, #4
    blt 9101f
    cmp r5, #8
    blt 9102f
    cmp r5, #0x60
    blt 9101f
    cmp r5, #0x68
    blt 9102f
9101:
    next_random
    \store r4, [r6, r5]
9102:
    add r5, r5, #\step
    cmp r5, #0x70
    blt 9100b
    .endm

    .macro read_all base, load, step
    ldr r6, =\base
    mov r5, #0
9103:
    \load r0, [r6, r5]
    tell r0
    add r5, r5, #\step
    cmp r5, #0x70
    blt 9103b
    .endm

    .macro read_engine base
    read_all \base, ldrb, 1
    read_all \base, ldrh, 2
    read_all \base, ldr, 4
    .endm

    @ one width of writes to both engines, then what reads back, then a saved console
    .macro round store, step
    write_all IO, \store, \step
    write_all ENGINE_B, \store, \step
    read_engine IO
    read_engine ENGINE_B
    snap
    .endm

main9:
    ldr r4, =0x2D2D2D2D
    set16 POWCNT1, ALL_ON
    round strb, 1
    round strh, 2
    round str, 4

    @ with both engines off, DISPCNT and MASTER_BRIGHT alone take writes
    set16 POWCNT1, ALL_ON - ENGINE_A_ON - ENGINE_B_ON
    round strb, 1
    round strh, 2
    round str, 4
    set16 POWCNT1, ALL_ON
    read_engine IO
    read_engine ENGINE_B

    @ affine reference points: bit 27 extends the sign, and a clear one leaves bits 28 to 31
    poke IO + 0x28, 0xF7FFFFFF
    poke IO + 0x2C, 0x08000000
    set16 IO + 0x38, 0x1234
    set16 IO + 0x3A, 0x0800
    set16 IO + 0x3E, 0xF001
    set16 ENGINE_B + 0x2A, 0xF7FF
    set16 ENGINE_B + 0x2E, 0x0FFF
    poke ENGINE_B + 0x38, 0x68000000
    snap

    @ bit 15 of POWCNT1 alone swaps the screens
    set16 POWCNT1, ALL_ON - SCREEN_SWAP
    snap
    set16 POWCNT1, ALL_ON

    @ BG0HOFS with rendering on and off and engine A on and off
    set16 IO + 0x10, 0x01AB
    set8 IO + 0x10, 0x55
    set8 IO + 0x11, 0x01
    poke IO + 0x10, 0x00120134
    set16 POWCNT1, ALL_ON - 4
    set16 IO + 0x10, 0x00FF
    set8 IO + 0x11, 0x01
    set16 POWCNT1, ALL_ON - ENGINE_A_ON
    set16 IO + 0x10, 0x0133
    set8 IO + 0x10, 0x77
    poke IO + 0x10, 0x00560178
    set16 ENGINE_B + 0x10, 0x0111
    set16 POWCNT1, ALL_ON
    snap

    @ a DMA channel writes the registers and reads them back
    ldr r6, =SOURCE
    mov r5, #0
1:  next_random
    str r4, [r6, r5]
    add r5, r5, #4
    cmp r5, #0x100
    blt 1b
    poke DMA3SAD, SOURCE
    poke DMA3DAD, IO + 8
    poke DMA3CNT, 0x84000000 + 22
    poke DMA3SAD, SOURCE + 0x60
    poke DMA3DAD, ENGINE_B
    poke DMA3CNT, 0x80000000 + 48
    poke DMA3SAD, IO
    poke DMA3DAD, SINK
    poke DMA3CNT, 0x84000000 + 24
    poke DMA3SAD, ENGINE_B
    poke DMA3DAD, SINK + 0x60
    poke DMA3CNT, 0x80000000 + 48
    ldr r6, =SINK
    mov r5, #0
2:  ldr r0, [r6, r5]
    tell r0
    add r5, r5, #4
    cmp r5, #0xC0
    blt 2b
    snap

    @ the ARM7 writes the same addresses and reaches no engine
    signal 1
    await 2
    read_engine IO
    read_engine ENGINE_B
    snap
    done
#endif

#ifdef ARM7
main7:
    await 1
    ldr r4, =0xFFFFFFFF
    poke IO, 0xFFFFFFFF
    poke ENGINE_B, 0xFFFFFFFF
    set16 IO + 8, 0xFFFF
    set8 IO + 0x10, 0xFF
    set16 IO + 0x50, 0xFFFF
    set16 IO + 0x6C, 0x8010
    set16 ENGINE_B + 0x48, 0xFFFF
    ldr r6, =IO
    ldr r0, [r6]
    tell r0
    ldrh r0, [r6, #8]
    tell r0
    ldrb r0, [r6, #0x6C]
    tell r0
    ldr r6, =ENGINE_B
    ldr r0, [r6]
    tell r0
    signal 2
    done
#endif
