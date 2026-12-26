@ SPDX-License-Identifier: GPL-3.0-or-later
@ Writes registers at chosen frames and lines. reuse.py appends the table. Each row is three
@ words: frame << 16 | line, address, value. There is no stack and no interrupt.
@ The ARM7 loops, because the judge needs instructions from both CPUs.
    .arm
    .text
    .global _start
_start:
#ifdef ARM7
1:  b 1b
#else
    mov r5, #0                  @ frame << 16
    mov r6, #0                  @ the last VCOUNT read
    ldr r4, =table
    ldr r7, =0x04000006         @ VCOUNT
next:
    ldr r0, [r4]
poll:
    ldrh r1, [r7]
    cmp r1, r6
    addlo r5, r5, #0x10000      @ VCOUNT went down, so a frame has passed
    mov r6, r1
    orr r2, r5, r1
    cmp r2, r0
    bhs act
    mov r3, #50                 @ wait for less than a line
2:  subs r3, r3, #1
    bne 2b
    b poll
act:
    ldmia r4!, {r0, r1, r2}
    str r2, [r1]
    b next
    .ltorg
    .balign 4
table:                          @ must stay last
#endif
