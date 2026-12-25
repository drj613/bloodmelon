@ SPDX-License-Identifier: GPL-3.0-or-later
@ One CPU writes over code the other has run and will run again, in main RAM and in shared
@ WRAM, by store and by DMA.
#include "common.h"

#define DMA3     0x040000D4
#define MAIN9    ROUTINES               /* run by the ARM9 */
#define MAIN7    (ROUTINES + 0x100)     /* run by the ARM7 */
#define SHARED9  0x03004100             /* the ARM9 runs it in bank 1 */

#ifdef ARM9
main9:
    mov r1, #0                          @ all shared WRAM, to fill it
    ldr r0, =0x04000247
    strb r1, [r0]
    routine 0x03000100, 0x11            @ bank 0, the ARM7 side
    routine SHARED9, 0x21
    routine MAIN9, 1
    routine MAIN7, 1
    mov r1, #1                          @ ARM9 bank 1, ARM7 bank 0
    ldr r0, =0x04000247
    strb r1, [r0]
    run MAIN9, 1
    run SHARED9, 0x21
    signal 1
    await 1
    run MAIN9, 2                        @ the ARM7 has written MAIN9
    run SHARED9, 0x21

    ldr r0, =MOV_R0 + 2                 @ now the ARM7's
    ldr r2, =MAIN7
    str r0, [r2]
    signal 2
    await 2
    run MAIN9, 3                        @ written by the ARM7's DMA

    mov r1, #2                          @ swap banks and write the ARM7's side
    ldr r0, =0x04000247
    strb r1, [r0]
    ldr r0, =MOV_R0 + 0x12
    ldr r2, =0x03000100                 @ bank 0 again, now the ARM9's
    str r0, [r2]
    mov r1, #1
    ldr r0, =0x04000247
    strb r1, [r0]
    signal 3
    await 3
    done
#else
main7:
    await 1
    run MAIN7, 1
    run 0x03000100, 0x11
    ldr r2, =MAIN9
    ldr r0, =MOV_R0 + 2
    str r0, [r2]
    signal 1
    await 2
    run MAIN7, 2
    ldr r0, =DMA3
    ldr r1, =new3
    ldr r2, =MAIN9
    ldr r3, =0x84000001
    stmia r0, {r1-r3}
    nop
    nop
    signal 2
    await 3
    run 0x03000100, 0x12
    signal 3
    done
new3:
    .word MOV_R0 + 3
#endif
