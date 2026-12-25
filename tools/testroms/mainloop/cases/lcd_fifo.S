@ SPDX-License-Identifier: GPL-3.0-or-later
@ The display FIFO. A frame feeds it when, at its start, the display or a capture reads it
@ or a DMA waits for it: one of the three in each frame, and none in the first. A capture
@ runs, and its bit clears at VBlank, only when the bit is set as the frame starts.

#include "mainloop.h"

#define DISPCNT     IO
#define CAPTURE     IO + 0x64
#define DMA0        IO + 0xB0
#define FIFO        IO + 0x68
@ on, at each FIFO request, repeating, 4 words to a fixed address
#define FIFO_DMA    0xA6400004
@ capture from a blend of the screen and the FIFO
#define FIFO_CAPTURE ((1 << 25) | (2 << 29))

#ifdef ARM9
    @ halts until the HBlank of line r4
trace:
    push {lr}
1:  wake
    tst r2, #IRQ_HBLANK
    beq 1b
    ldr r3, =IO + 6
    ldrh r3, [r3]
    cmp r3, r4
    bne 1b
    pop {lr}
    bx lr
    .ltorg

    .macro to line
    ldr r4, =\line
    bl trace
    .endm

    .macro start_dma
    poke DMA0, 0x02200000
    poke DMA0 + 4, FIFO
    poke DMA0 + 8, FIFO_DMA
    .endm

    .macro stop_dma
    peek DMA0 + 8
    poke DMA0 + 8, 0
    .endm

    @ the DMA waits from line 1 to line 3, after the frame has decided
    .macro during_frame
    to 1
    start_dma
    to 3
    stop_dma
    .endm

main9:
    poke16 IO + 4, 0x18             @ VBlank and HBlank interrupts
    irqs IRQ_VBLANK | IRQ_HBLANK
    during_frame                    @ frame 0: nothing reads the FIFO
    poke8 DISPCNT + 2, 3            @ display mode 3 from the next frame on
    to 200
    during_frame                    @ frame 1: the display reads it
    pool
    poke16 DISPCNT + 2, 2           @ display mode 2
    poke CAPTURE, (1 << 31) | FIFO_CAPTURE
    to 262
    poke16 IO + 6, 0                @ still pending as line 0 starts, and names line 0
    during_frame                    @ frame 2: a capture reads it
    to 200                          @ whose VBlank clears the capture bit
    peek CAPTURE
    poke CAPTURE, 2 << 29           @ a blend with VRAM, not the FIFO: nothing reads it
    start_dma                       @ frame 3: only the DMA asks
    pool
    to 3
    stop_dma
    poke8 CAPTURE + 3, 0x80         @ no capture starts in this frame, so
    to 200                          @ its VBlank leaves the bit set
    peek CAPTURE
    finish
#else
main7:
    done
#endif
