@ SPDX-License-Identifier: GPL-3.0-or-later
@ Both kinds of matrix stack pushed, popped, stored and restored past their ends, then
@ GXSTAT bit 15 written to clear the error. The matrices are read back after each command.

#include "geometry.h"

#define ONCE(command, value)    .word command, 1, value
#define PUSH                    ONCE(0x11, 0)
#define POP(n)                  ONCE(0x12, n)
#define STORE(n)                ONCE(0x13, n)
#define RESTORE(n)              ONCE(0x14, n)
#define MOVE(x, y, z)           .word 0x1C, 3, x, y, z

#ifdef ARM9
main9:
    start
    draw_scene
    idle
    ldr r2, =projection
    ldr r3, =check
    bl run_list
    bl clear16
    ldr r2, =texture
    ldr r3, =check
    bl run_list
    bl clear32
    ldr r2, =position
    ldr r3, =check
    bl run_list
    bl clear8
    ldr r2, =vector
    ldr r3, =check
    bl run_list
    ldr r2, =queued
    ldr r3, =nothing
    bl run_list
    stat
    stat
    idle
    bl results
    bl clear32
    finish
    .ltorg

check:
    push {lr}
    stat
    idle
    bl results
    pop {pc}

    @ the error cleared three ways, with the projection and texture stacks
clear16:
    push {lr}
    mov r0, #0x8000
    add r1, r8, #STAT
    strh r0, [r1]
    b 1f
clear32:
    push {lr}
    mov r0, #0x8000
    str r0, [r8, #STAT]
    b 1f
clear8:
    push {lr}
    mov r0, #0x80
    add r1, r8, #STAT
    strb r0, [r1, #1]
1:  stat
    pop {pc}

projection:
    ONCE(0x10, 0)
    MOVE(0x100, 0, 0)
    PUSH
    MOVE(0, 0x200, 0)
    PUSH
    MOVE(0, 0, 0x300)
    PUSH
    POP(1)
    POP(1)
    POP(1)
    POP(1)
    STORE(5)
    MOVE(7, 7, 7)
    RESTORE(3)
    PUSH
    PUSH
    END_LIST
texture:
    ONCE(0x10, 3)
    MOVE(0x40, 0, 0)
    PUSH
    MOVE(0, 0x50, 0)
    PUSH
    POP(1)
    POP(1)
    STORE(2)
    MOVE(1, 2, 3)
    RESTORE(9)
    PUSH
    PUSH
    END_LIST
position:
    ONCE(0x10, 2)
    .rept 34
    MOVE(0x1000, 0x100, 0x10)
    PUSH
    .endr
    POP(1)
    POP(31)                         @ 31 up
    POP(0x20)                       @ 32 down
    .rept 4
    POP(1)
    .endr
    POP(0x3E)                       @ 2 down
    POP(5)
    STORE(30)
    MOVE(1, 1, 1)
    STORE(31)
    RESTORE(30)
    RESTORE(31)
    STORE(5)
    MOVE(2, 2, 2)
    RESTORE(5)
    PUSH
    POP(1)
    END_LIST
vector:
    ONCE(0x10, 1)
    MOVE(0x500, 0x600, 0x700)
    PUSH
    MOVE(1, 0, 0)
    POP(1)
    STORE(31)
    MOVE(0, 1, 0)
    RESTORE(31)
    .rept 34
    PUSH
    .endr
    POP(0x3F)
    POP(0x20)
    END_LIST
queued:
    .rept 12
    PUSH
    MOVE(3, 3, 3)
    .endr
    .rept 14
    POP(1)
    .endr
    ONCE(0x10, 0)
    PUSH
    POP(1)
    ONCE(0x10, 2)
    END_LIST
    geometry_routines
#else
    only_arm9
#endif
