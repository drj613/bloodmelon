@ SPDX-License-Identifier: GPL-3.0-or-later
@ A full geometry FIFO stalls the ARM9: on its own writes, and on a DMA's writes while a
@ second DMA waits for the next HBlank. The ARM9's time shows each part advance.

#include "mainloop.h"

#define BOX_TEST    IO + 0x5C0      /* three words, about 100 cycles */
#define TM0         IO + 0x100
#define DMA0        IO + 0xB0
#define DMA1        IO + 0xBC
@ on, immediate, 32 bits, fixed destination, 600 words
#define FILL        0x84400258
@ on, at each HBlank, repeating, 32 bits, 8 words
#define AT_HBLANK   0x96000008

#ifdef ARM9
main9:
    poke TM0, 0x00810000            @ 64 cycles to a count
    ldr r1, =BOX_TEST
    mov r4, #12
1:  mov r2, #40
2:  str r2, [r1]
    subs r2, r2, #1
    bne 2b
    peek TM0
    subs r4, r4, #1
    bne 1b
    pool
    poke DMA1, 0x02200000
    poke DMA1 + 4, 0x02210000
    poke DMA1 + 8, AT_HBLANK
    poke DMA0, 0x02200000
    poke DMA0 + 4, BOX_TEST
    poke DMA0 + 8, FILL
    peek TM0
    peek IO + 4
    poke DMA1 + 8, 0
    finish
#else
main7:
    done
#endif
