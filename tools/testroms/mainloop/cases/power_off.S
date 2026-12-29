@ SPDX-License-Identifier: GPL-3.0-or-later
@ The ARM7 turns the power off through the power management chip. The instruction that
@ writes is not the last one: the slice that runs finishes first. The ARM7 then starts a
@ DMA, which ends its turn, so the slice has another turn for it to run in. Both CPUs store
@ to the report port for as long as the slice lasts.
@ frames: 1

#include "mainloop.h"

#define SPICNT  0x040001C0
#define SPIDATA 0x040001C2

#ifdef ARM9
main9:
    ldr r12, =0x600D0009
    str r12, [r11, #0x3FC]
    signal 1
    mov r0, #0
1:  add r0, r0, #1              @ until the console is off
    str r0, [r11]
    b 1b
    .ltorg
#endif

#ifdef ARM7
main7:
    await 1
    ldr r12, =0x600D0007
    str r12, [r11, #0x3FC]

    ldr r4, =0x040000B0         @ DMA 0, ready to start: 16 words of this program
    adr r0, main7
    str r0, [r4]
    ldr r0, =0x03804000
    str r0, [r4, #4]
    ldr r5, =0x84000010

    poke16 SPICNT, 0x8800       @ power management, held
    poke16 SPIDATA, 0x00        @ write register 0
1:  ldr r12, =SPICNT
    ldrh r0, [r12]
    tst r0, #0x80
    bne 1b
    poke16 SPICNT, 0x8000       @ last byte
    poke16 SPIDATA, 0x4F        @ bit 6: power off; the low four bits stay as written
    str r5, [r4, #8]            @ DMA 0 starts

    mov r0, #0
2:  add r0, r0, #1
    str r0, [r11]
    b 2b
    .ltorg
#endif
