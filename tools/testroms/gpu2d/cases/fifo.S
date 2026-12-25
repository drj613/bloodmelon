@ SPDX-License-Identifier: GPL-3.0-or-later
@ The display FIFO: written by the ARM9 in each width and by a DMA channel that starts
@ for it, and the line it delivers.
@ frames: 20

#include "common.h"
#include "gpu2d.h"

#define SOURCE     0x02200000
#define FIFO       (IO + 0x68)
#define DMA3SAD    (IO + 0xD4)
#define DMA3DAD    (IO + 0xD8)
#define DMA3CNT    (IO + 0xDC)
@ on the FIFO, 4 words, the same address, again each time
#define FIFO_DMA   0xA6400004
#define FROM_FIFO  0x00030000
#define PICTURE    0x00010000

#ifdef ARM9
    @ eight pixels in words of two, each value one more than the last
    .macro feed count
    mov r5, #\count
9100:
    str r4, [r6]
    add r4, r4, r7
    subs r5, r5, #1
    bne 9100b
    .endm

main9:
    set16 POWCNT1, ALL_ON
    ldr r0, =SOURCE                 @ a picture's worth of pixels, no two alike
    ldr r1, =0x00010000
    ldr r2, =0x00020002
    ldr r3, =0x6000
1:  str r1, [r0], #4
    add r1, r1, r2
    subs r3, r3, #1
    bne 1b
    ldr r4, =0x11110010             @ what `feed` writes
    ldr r6, =FIFO
    ldr r7, =0x00020002

    poke IO, FROM_FIFO              @ read at the next frame's start
    snap
    at_line 2
    feed 4
    at_line 3
    snap
    at_line 10
    feed 9
    at_line 11
    snap

    @ 8 and 16 bits
    at_line 20
    set16 FIFO, 0x1001
    set16 FIFO + 2, 0x1002
    set16 FIFO, 0x1003
    set8 FIFO, 0x21
    set8 FIFO + 1, 0x99
    set8 FIFO + 2, 0x22
    set8 FIFO + 3, 0x99
    set8 FIFO, 0x23
    at_line 22
    snap

    @ the channel feeds it
    poke DMA3SAD, SOURCE
    poke DMA3DAD, FIFO
    poke DMA3CNT, FIFO_DMA
    snap
    at_line 5
    snap
    at_line 100
    snap
    at_line 193                     @ VBlank puts both pointers back
    snap
    poke DMA3CNT, 0
    feed 3
    at_line 200
    snap
    poke IO, PICTURE
    poke DMA3CNT, FIFO_DMA          @ a channel on the FIFO keeps it running
    snap
    at_line 50
    snap
    poke DMA3CNT, 0
    at_line 60
    feed 2
    snap
    at_line 5
    feed 2
    at_line 50
    snap                            @ nothing runs it now
    poke IO, FROM_FIFO              @ not before the next frame
    at_line 2
    feed 2
    at_line 4
    snap
    at_line 100
    set16 VCOUNT_AT, 0              @ lines run again, with no new frame
    past_line 100
    at_line 30
    snap
    done
#endif

#ifdef ARM7
main7:
    done
#endif
