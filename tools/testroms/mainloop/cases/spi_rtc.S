@ SPDX-License-Identifier: GPL-3.0-or-later
@ The ARM7's SPI bus and real time clock: the registers in every width, the three chips
@ behind the bus, the transfer's length and interrupt, and the clock's interrupt, which
@ RCNT gates. Every value read is in a record that the replay compares.

#include "mainloop.h"

#define SPI     0x040001C0
#define RTC     0x04000138
#define RCNT    0x04000134
#define IRQ_SPI (1 << 23)

#ifdef ARM9
main9:
    await 1
    done
    .ltorg
#endif

#ifdef ARM7
    @ r4 holds SPICNT's address, r5 the clock's

    .macro spicnt value
    ldr r0, =\value
    strh r0, [r4]
    .endm

    @ sends a byte and reports the byte that came back
    .macro xfer value
    mov r1, #\value
    bl spi
    .endm

    .macro cmd value
    mov r1, #\value
    bl rtc_out
    .endm

    .macro answer
    bl rtc_in
    tell r1
    .endm

    .macro rtc value
    mov r0, #\value
    strh r0, [r5]
    .endm

    @ select low, then high: a new command
    .macro begin
    rtc 2
    rtc 6
    .endm

    .macro flags
    ldr r12, =IRQS + 0x14
    ldr r2, [r12]
    tell r2
    str r2, [r12]
    .endm

main7:
    ldr r4, =SPI
    ldr r5, =RTC
    irqs 0

    @ the power management chip: read registers 0 and 4, write 4
    spicnt 0x8800
    xfer 0x80
    spicnt 0x8000
    xfer 0
    spicnt 0x8800
    xfer 0x84
    spicnt 0x8000
    xfer 0
    spicnt 0x8800
    xfer 0x04
    spicnt 0x8000
    xfer 0x05
    spicnt 0x8800
    xfer 0x84
    xfer 0                      @ held: every byte reads the register
    spicnt 0x8000
    xfer 0

    @ the flash: identity, at another baud rate
    spicnt 0x8901
    xfer 0x9F
    xfer 0
    xfer 0
    spicnt 0x8101
    xfer 0
    @ the user's name, at 0x1FE06
    spicnt 0x8902
    xfer 0x03
    xfer 0x01
    xfer 0xFE
    xfer 0x06
    .rept 8
    xfer 0
    .endr
    spicnt 0x8102
    xfer 0
    @ the MAC address, at 0x36, and the calibration with the checksum behind it, at 0x1FE58
    spicnt 0x8903
    xfer 0x03
    xfer 0x00
    xfer 0x00
    xfer 0x36
    .rept 5
    xfer 0
    .endr
    spicnt 0x8103
    xfer 0
    spicnt 0x8900
    xfer 0x03
    xfer 0x01
    xfer 0xFE
    xfer 0x58
    .rept 27
    xfer 0
    .endr
    spicnt 0x8100
    xfer 0
    @ write enable, status, write two bytes, read them back
    spicnt 0x8100
    xfer 0x06
    spicnt 0x8900
    xfer 0x05
    spicnt 0x8100
    xfer 0
    spicnt 0x8900
    xfer 0x0A
    xfer 0x00
    xfer 0x02
    xfer 0x00
    xfer 0x5A
    spicnt 0x8100
    xfer 0xA5
    spicnt 0x8900
    xfer 0x03
    xfer 0x00
    xfer 0x02
    xfer 0x00
    xfer 0
    spicnt 0x8100
    xfer 0

    @ the touch screen controller: both positions with the pen up, the microphone in 12 and
    @ 8 bits, the temperature
    spicnt 0x8A00
    xfer 0xD0
    xfer 0
    xfer 0x90
    xfer 0
    xfer 0xE0
    xfer 0
    xfer 0xE8
    xfer 0
    xfer 0x80
    xfer 0
    spicnt 0x8200
    xfer 0

    @ the registers in every width, at every address
    spicnt 0x8900
    ldr r0, =0x9F
    strb r0, [r4, #2]
    bl wait
    strh r0, [r4, #2]
    bl wait
    ldrb r0, [r4, #2]
    tell r0
    ldrh r0, [r4, #2]
    tell r0
    ldr r0, [r4]
    tell r0
    ldrb r0, [r4]
    tell r0
    ldrb r0, [r4, #1]
    tell r0
    ldrb r0, [r4, #3]
    tell r0
    mov r0, #3
    strb r0, [r4]               @ no register takes these
    strb r0, [r4, #1]
    strb r0, [r4, #3]
    ldr r0, [r4]
    tell r0
    ldr r0, =0x009F8100         @ control and data at once
    str r0, [r4]
    bl wait
    ldr r0, [r4]
    tell r0
    mov r0, #0                  @ bus off: the byte goes nowhere
    strh r0, [r4]
    mov r0, #0x9F
    strh r0, [r4, #2]
    ldrh r0, [r4, #2]
    tell r0
    ldrh r0, [r4]
    tell r0

    @ a second transfer while one runs is dropped, and the transfer's interrupt
    irqs IRQ_SPI
    spicnt 0xC103
    mov r0, #0x05
    strh r0, [r4, #2]
    ldrh r0, [r4]               @ busy
    tell r0
    mov r0, #0x9F
    strh r0, [r4, #2]
    wake
    tell r2
    ldrh r0, [r4]
    tell r0
    ldrh r0, [r4, #2]
    tell r0
    irqs 0

    @ the clock: status 1 and 2, date and time, the free register in the other bit order
    begin
    cmd 0x86
    answer
    begin
    cmd 0xC6
    answer
    begin
    cmd 0xA6
    .rept 7
    answer
    .endr
    begin
    cmd 0x76
    cmd 0x3C
    begin
    cmd 0x6F
    answer
    @ a new time, read back
    begin
    cmd 0x66
    cmd 0x23
    cmd 0x59
    cmd 0x58
    begin
    cmd 0xE6
    .rept 3
    answer
    .endr
    rtc 2

    @ the register in every width
    ldr r0, =0x1256
    strh r0, [r5]
    ldr r0, [r5]
    tell r0
    mov r0, #0x16
    strb r0, [r5]
    ldrh r0, [r5]
    tell r0
    ldrb r0, [r5]
    tell r0
    ldrb r0, [r5, #1]
    tell r0
    ldrb r0, [r5, #2]
    tell r0
    mov r0, #0x02
    strb r0, [r5, #1]           @ no register takes this
    ldr r0, =0x34567812
    str r0, [r5]
    ldr r0, [r5]
    tell r0
    rtc 2

    @ the 16 Hz interrupt: first with RCNT off the clock's line, then on it
    begin
    cmd 0x16                    @ interrupt 1's frequency: 16 Hz
    cmd 0x10
    begin
    cmd 0x46
    cmd 0x01
    flags                       @ RCNT is 0x8000 after a direct boot: nothing
    begin
    cmd 0x46
    cmd 0x00
    poke16 RCNT, 0x8100
    begin
    cmd 0x46
    cmd 0x01
    flags
    begin
    cmd 0x46
    cmd 0x00

    @ the 32 kHz output raises it on every tick, so the wake is the next tick
    irqs IRQ_RTC
    poke 0x04000100, 0          @ timer 0 counts from here
    poke16 0x04000102, 0x80
    begin
    cmd 0x46
    cmd 0x08
    wake
    tell r2
    peek16 0x04000100
    wake
    tell r2
    peek16 0x04000100
    begin
    cmd 0x46
    cmd 0x00
    rtc 2
    irqs 0

    signal 1
    finish
    .ltorg

    @ r1: the byte to send. Reports the byte that came back.
spi:
    strh r1, [r4, #2]
1:  ldrh r0, [r4]
    tst r0, #0x80
    bne 1b
    ldrh r0, [r4, #2]
    tell r0
    bx lr

    @ r0 kept
wait:
    ldrh r1, [r4]
    tst r1, #0x80
    bne wait
    bx lr

    @ r1: the byte, low bit first. The guest drives the data pin.
rtc_out:
    mov r2, #8
1:  and r0, r1, #1
    orr r0, r0, #0x14
    strh r0, [r5]
    orr r0, r0, #2
    strb r0, [r5]
    mov r1, r1, lsr #1
    subs r2, r2, #1
    bne 1b
    bx lr

    @ r1: the byte read
rtc_in:
    mov r1, #0
    mov r2, #0
1:  mov r0, #4
    str r0, [r5]
    ldrh r0, [r5]
    and r0, r0, #1
    orr r1, r1, r0, lsl r2
    mov r0, #6
    strh r0, [r5]
    add r2, r2, #1
    cmp r2, #8
    blt 1b
    bx lr
    .ltorg
#endif
