@ SPDX-License-Identifier: GPL-3.0-or-later
@ DMA to and from I/O registers at unaligned addresses. The registers see the address
@ aligned to the transfer's width, and the aligned address also picks the part that answers:
@ 0x04000247 by 16 or 32 bits goes to the VRAM registers, and 0x04000309 by 16 bits or
@ 0x04000309 to 0x0400030B by 32 bits goes to BIOSPROT. DISPCNT written this way feeds the
@ display FIFO from the next frame on.

#include "mainloop.h"

#define DMA0        IO + 0xB0
#define VALUE       0x02200000

    @ moves n units from src to dst; control holds the width
    .macro dma src, dst, control, n
    poke DMA0, \src
    poke DMA0 + 4, \dst
    poke DMA0 + 8, \control + \n
    .endm

    .macro load value
    poke VALUE, \value
    .endm

#define HALF    0x80000000
#define WORD    0x84000000

#ifdef ARM9
#define OUT     0x05000400          /* palette */
main9:
    load 0x00030000                 @ display mode 3
    dma VALUE, IO + 0x002, WORD, 1
    load 0x0000FFF0                 @ timer 0's reload
    dma VALUE, IO + 0x101, HALF, 1
    poke16 IO + 0x102, 0x0080
    peek IO + 0x100
    load 0x00000018
    dma VALUE, IO + 0x211, WORD, 1
    peek IRQS + 0x10
    load 0x00000001
    dma VALUE, IO + 0x209, HALF, 1
    peek IRQS + 0x08
    load 0x00000080
    dma VALUE, IO + 0x205, HALF, 1
    peek16 IO + 0x204
    pool
    load 0x00640038                 @ DISPSTAT, and the next line is 100
    dma VALUE, IO + 0x006, WORD, 1
    peek IO + 4
    dma IO + 0x211, OUT, HALF, 2
    dma IO + 0x006, OUT + 4, WORD, 1
    dma IO + 0x101, OUT + 8, HALF, 1
    dma IO + 0x209, OUT + 12, WORD, 1
    peek IO + 4
    pool
    load 0x00000100                 @ WRAMCNT 1, in the byte above VRAMCNT_G
    dma VALUE, IO + 0x247, HALF, 1
    peek8 IO + 0x247
    load 0x02000000                 @ WRAMCNT 2, above VRAMCNT_E to G
    dma VALUE, IO + 0x247, WORD, 1
    peek8 IO + 0x247
    dma IO + 0x247, VALUE, HALF, 1
    peek VALUE
    dma IO + 0x247, VALUE, WORD, 1
    peek VALUE
    finish
#else
#define OUT     0x02200100
main7:
    ldr r0, =0x02200200             @ the ARM7's own source word
    ldr r1, =0x00000018
    str r1, [r0]
    dma 0x02200200, IO + 0x212, WORD, 1
    peek IRQS + 0x10
    poke IRQS + 0x10, 0
    ldr r0, =0x02200200
    ldr r1, =0x0000FF00
    str r1, [r0]
    dma 0x02200200, IO + 0x105, HALF, 1
    poke16 IO + 0x106, 0x0080
    peek IO + 0x104
    dma IO + 0x105, OUT, HALF, 1
    peek OUT
    dma IO + 0x006, OUT, WORD, 1
    peek OUT
    dma IO + 0x309, OUT, HALF, 1    @ BIOSPROT, which the direct boot has set
    peek OUT
    dma IO + 0x30B, OUT, WORD, 1
    peek OUT
    dma OUT, IO + 0x309, HALF, 1    @ refused: the register is not 0
    peek16 IO + 0x308
    done
#endif
