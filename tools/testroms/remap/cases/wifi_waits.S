@ SPDX-License-Identifier: GPL-3.0-or-later
@ Wi-Fi power and wait states changed between accesses, and by code running from Wi-Fi
@ RAM, in ARM and Thumb state.
#include "common.h"

#define POWCNT2     0x04000304
#define WIFIWAITCNT 0x04000206
#define WIFI0       0x04804000       /* Wi-Fi RAM in the first wait state region */
#define WIFI1       0x0480C000       /* and its repeat in the second */

#ifdef ARM9
main9:
    done
#else
    .macro set reg, value
    ldr r0, =\reg
    ldr r1, =\value
    strh r1, [r0]
    .endm

    .macro touch
    ldr r2, =WIFI0 + 0x800
    ldr r3, [r2]
    ldrh r3, [r2]
    ldmia r2, {r3-r6}
    str r3, [r2, #0x40]
    ldr r2, =WIFI1 + 0x800
    ldr r3, [r2]
    str r3, [r2, #0x40]
    tell r3
    .endm

main7:
    touch                               @ powered off
    set POWCNT2, 3
    ldr r2, =WIFI0 + 0x800
    ldr r3, =0x12345678
    str r3, [r2]
    touch
    set WIFIWAITCNT, 0x00
    touch
    set WIFIWAITCNT, 0x3F
    touch
    set WIFIWAITCNT, 0x15
    touch
    set POWCNT2, 1
    touch
    set POWCNT2, 3
    touch
    pool

    @ ARM code in Wi-Fi RAM retimes the region it is fetched from
    adr r0, in_wifi
    ldr r1, =WIFI0
    adr r2, in_wifi_end
1:  ldr r3, [r0], #4
    str r3, [r1], #4
    cmp r0, r2
    blo 1b
    ldr r0, =WIFIWAITCNT
    ldr r2, =WIFI0 + 0x800
    ldr r4, =WIFI0
    call r4

    @ the same in Thumb state
    adr r0, thumb_in_wifi
    bic r0, r0, #1
    ldr r1, =WIFI0 + 0x100
    mov r3, #8
1:  ldr r5, [r0], #4
    str r5, [r1], #4
    subs r3, r3, #1
    bne 1b
    ldr r0, =WIFIWAITCNT
    ldr r4, =WIFI0 + 0x101
    call r4

    @ and with the wait states changed from outside, then jumped into again
    set WIFIWAITCNT, 0x3F
    ldr r0, =WIFIWAITCNT
    ldr r4, =WIFI0
    call r4
    ldr r0, =WIFIWAITCNT
    ldr r4, =WIFI0 + 0x101
    call r4
    done

    .ltorg
    .balign 4
in_wifi:
    mov r1, #0x00
    strh r1, [r0]                       @ WIFIWAITCNT
    nop
    nop
    ldr r3, [r2]
    tell r3
    mov r1, #0x3F
    strh r1, [r0]
    nop
    nop
    ldr r3, [r2]
    tell r3
    mov r1, #0x15
    strh r1, [r0]
    nop
    ldr r3, [r2]
    tell r3
    bx lr
in_wifi_end:

    .thumb
    .balign 4
thumb_in_wifi:
    mov r6, r11
    movs r1, #0x00
    strh r1, [r0]
    nop
    nop
    ldr r3, [r2]
    str r3, [r6]
    movs r1, #0x3F
    strh r1, [r0]
    nop
    nop
    ldr r3, [r2]
    str r3, [r6]
    bx lr
    nop
    .balign 4
    .arm
#endif
