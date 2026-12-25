@ SPDX-License-Identifier: GPL-3.0-or-later
@ The Wi-Fi unit: POWCNT2 and WIFIWAITCNT, registers and RAM in every width, DMA, code in
@ its RAM, the microsecond counter, its interrupt, and a probe request that the built-in
@ access point answers. Every value read is in a record that the replay compares.

#include "mainloop.h"

#define WIFIWAITCNT (IO + 0x206)
#define POWCNT2     (IO + 0x304)
#define DMA3        (IO + 0x0D4)
#define IRQ_WIFI    (1 << 24)

#define REG         0x04808000      /* the unit's registers */
#define RAM         0x04804000
#define W_MODE      (REG + 0x004)
#define W_IF        (REG + 0x010)
#define W_IE        (REG + 0x012)
#define W_POWER_US  (REG + 0x036)
#define W_STATE     (REG + 0x03C)
#define W_RANDOM    (REG + 0x044)
#define W_DOWN_CTRL (REG + 0x048)
#define W_US_COUNT  (REG + 0x0F8)
#define RX_DONE     0x0001          /* the unit's own flags */
#define TX_DONE     0x0002
#define BEACON      0x4000

#define SOURCE      0x02100000
#define COPY        0x02101000

#ifdef ARM9
main9:
    await 1                         @ the ARM7 has the unit on and words in its RAM
    peek16 REG
    peek8 REG
    peek RAM
    poke16 RAM, 0x1111              @ the ARM9 has no Wi-Fi
    poke RAM + 4, 0x22222222
    signal 1
    finish
    .ltorg
#endif

#ifdef ARM7
    .macro at32 addr
    peek \addr
    .endm

    .macro w reg, value
    poke16 REG + \reg, \value
    .endm

    .macro r reg
    peek16 REG + \reg
    .endm

    @ DMA3, starting at once, and the words it moved
    .macro dma source, dest, count, control
    poke DMA3, \source
    poke DMA3 + 4, \dest
    poke DMA3 + 8, \control | \count
    peek DMA3 + 8
    .endm

    .macro copied from, words
    ldr r4, =\from
    mov r5, #\words
9010:
    ldr r0, [r4], #4
    tell r0
    subs r5, r5, #1
    bne 9010b
    .endm

    @ looks at the unit's flags after each interrupt until one of `bits` is set, and takes it
    .macro flagged bits
9011:
    wake
    tell r2
    ldr r12, =W_IF
    ldrh r0, [r12]
    tell r0
    tst r0, #\bits
    beq 9011b
    mov r0, #\bits
    strh r0, [r12]
    .endm

main7:
    irqs 0

    @ off: reads 0, writes are dropped, WIFIWAITCNT does not change
    poke16 POWCNT2, 1
    poke16 RAM, 0x2222
    peek16 RAM
    peek16 REG
    poke16 WIFIWAITCNT, 0x15
    poke POWCNT2, 3
    peek16 WIFIWAITCNT
    poke16 WIFIWAITCNT, 0x0A        @ the wait states of all that follows
    peek16 WIFIWAITCNT
    peek16 REG                      @ W_ID
    peek16 0x04800000               @ the same register, at the start of the unit's region
    at32 RAM                        @ cleared at reset

    @ the RAM in every width; byte writes are dropped
    poke RAM, 0x89ABCDEF
    poke RAM + 4, 0x01234567
    poke16 RAM + 8, 0x1234
    poke8 RAM + 8, 0x55
    poke8 RAM + 9, 0x66
    signal 1
    await 1
    .irp at, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9
    peek8 RAM + \at
    .endr
    .irp at, 0, 1, 2, 4, 6, 8
    peek16 RAM + \at
    .endr
    at32 RAM
    at32 RAM + 2                    @ aligned, and the CPU rotates it
    at32 RAM + 4
    pool
    poke RAM + 0x1FFC, 0xCAFEF00D
    at32 RAM + 0x1FFC
    at32 0x04804000 + 0x8000        @ the window repeats every 32 KiB
    at32 RAM + 0x2000               @ no register and no RAM
    at32 0x0480FFFC
    at32 0x04810000                 @ past the unit
    poke 0x04810000, 0x12345678
    poke16 0x0480FFFE, 1
    poke 0x04900000, 1
    at32 0x04900000
    pool

    @ registers: the MAC address by words, halfwords and bytes
    poke REG + 0x018, 0x11BF0900
    w 0x01C, 0x3322
    poke8 REG + 0x018, 0xAA
    at32 REG + 0x018
    r 0x018
    peek8 REG + 0x018
    peek8 REG + 0x019
    peek8 REG + 0x01B
    r 0x044                         @ a read of W_RANDOM moves it
    peek8 REG + 0x044
    peek8 REG + 0x045
    at32 REG + 0x044
    w 0x158, 0x6000                 @ baseband register 0
    r 0x15C
    pool

    @ code in the unit's RAM, fetched with its wait states
    poke RAM + 0x100, MOV_R0 + 77
    poke RAM + 0x104, BX_LR
    run RAM + 0x100, 77

    @ a probe request to the access point by 16-bit DMA, and words both ways by 32-bit
    dma probe, RAM + 0x300, 24, 0x80000000
    at32 RAM + 0x300
    at32 RAM + 0x32C
    dma probe, RAM + 0x400, 4, 0x84000000
    dma RAM + 0x400, COPY, 4, 0x84000000
    copied COPY, 4
    dma RAM + 0x401, COPY + 0x20, 5, 0x80000000
    copied COPY + 0x20, 3
    dma RAM + 0x402, COPY + 0x60, 2, 0x84000000     @ words from and to a halfword address
    copied COPY + 0x60, 2
    dma RAM, RAM + 0x412, 2, 0x84000000
    at32 RAM + 0x410
    at32 RAM + 0x414
    pool

    @ the transceiver on: W_POWER_US clear, out of reset, woken by W_POWER_DOWN_CTRL
    poke 0x04000100, 0x00C1FEFA     @ timer 0 interrupts every half millisecond
    poke16 W_POWER_US, 0
    poke16 W_MODE, 1
    poke16 W_DOWN_CTRL, 2
    irqs IRQ_TIMER0 | IRQ_WIFI
1:  wake
    ldr r12, =W_STATE
    ldrh r0, [r12]
    tell r0
    tst r0, #0x200
    bne 1b
    poke16 W_DOWN_CTRL, 0
    r 0x040
    r 0x214                         @ RF status
    r 0x19C                         @ RF pins
    r 0x034

    @ the counter, and the beacon interrupt at 4096 us on it
    w 0x012, 0x4003                 @ beacon, sent, received
    w 0x010, 0xFFFF
    w 0x0F0, 0x1000
    w 0x0EA, 1
    w 0x0E8, 1
    r 0x0F8
    flagged BEACON
    r 0x0F8
    r 0x11C
    r 0x134
    w 0x0EA, 0
    w 0x010, 0xFFFF
    pool

    @ channel 6 by the two RF registers the firmware names
    w 0x17E, 0x014C
    w 0x17C, 5
    w 0x17E, 0x0245
    w 0x17C, 5
    r 0x180
    @ a receive buffer from 0x0C00 to 0x1F60
    w 0x050, 0x4C00
    w 0x052, 0x5F60
    w 0x056, 0x0600
    w 0x030, 0x8001
    w 0x05A, 0x0600
    w 0x058, 0x0C00
    w 0x0D0, 0xFFFF
    w 0x020, 0xF000                 @ the access point's BSSID
    w 0x022, 0x7777
    w 0x024, 0x7777
    r 0x054

    @ send from LOC1; the access point answers
    w 0x0A0, 0x8180
    w 0x0AE, 0x0001
    r 0x0B6
    flagged TX_DONE
    r 0x0B8
    at32 RAM + 0x300                @ the status the unit wrote to the TX header
    flagged RX_DONE
    r 0x054
    @ the frame: by the data port with DMA, then from the RAM
    w 0x058, 0x0C00
    dma REG + 0x060, COPY + 0x40, 16, 0x81000000
    copied COPY + 0x40, 8
    r 0x060
    r 0x058
    at32 RAM + 0x0C20
    at32 RAM + 0x0C24
    pool

    @ W_POWER_US stops the unit: the counter stands still
    poke16 W_POWER_US, 1
    r 0x0F8
    wake
    tell r2
    wake
    tell r2
    r 0x0F8
    poke16 W_POWER_US, 0
    wake
    tell r2
    r 0x0F8
    @ and so does POWCNT2
    poke16 POWCNT2, 1
    peek16 W_US_COUNT
    wake
    tell r2
    poke16 POWCNT2, 3
    r 0x0F8
    wake
    tell r2
    r 0x0F8

    irqs 0
    poke 0x04000100, 0
    signal 2
    finish
    .ltorg

    .align 2
    @ TX header (rate 2 Mbit/s, 40 bytes on air) and an 802.11 probe request
probe:
    .hword 0, 0, 0, 0, 0x0014, 40
    .hword 0x0040, 0
    .hword 0xF000, 0x7777, 0x7777   @ to the access point
    .hword 0x0900, 0x11BF, 0x3322   @ from the console
    .hword 0xF000, 0x7777, 0x7777
    .hword 0
    .hword 0, 0, 0, 0, 0, 0
#endif
