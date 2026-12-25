@ SPDX-License-Identifier: GPL-3.0-or-later
@ GBA slot wait states and ownership changed between accesses, and the protection unit's
@ cache bits over the slot. The slot is empty: the replay compares when each access lands.
#include "common.h"

#define EXMEMCNT 0x04000204
#define GBAROM   0x08000000
#define GBARAM   0x0A000000

    .macro slot
    ldr r2, =GBAROM
    ldr r3, [r2]
    ldr r3, [r2, #4]
    ldrh r3, [r2]
    ldmia r2, {r3-r6}
    ldr r2, =GBARAM
    ldrb r3, [r2]
    ldr r3, [r2]
    tell r3
    .endm

    .macro waits value
    ldr r0, =EXMEMCNT
    ldr r1, =\value
    strh r1, [r0]
    slot
    .endm

#ifdef ARM9
main9:
    waits 0x0000
    waits 0x0005
    waits 0x000A
    waits 0x001F
    waits 0x0000
    pool

    @ byte and word writes reach the register too
    ldr r0, =EXMEMCNT
    mov r1, #0x14
    strb r1, [r0]
    slot
    ldr r1, =0x0009
    str r1, [r0]
    slot

    ldr r0, =0x0800001D                 @ region 1: the slot, 32 MB
    REGION(1, r0)
    mov r0, #2
    CODE_CACHE(r0)
    DATA_CACHE(r0)
    ldr r0, =CTRL_BASE + CTRL_PU + CTRL_DCACHE
    CONTROL(r0)
    waits 0x0000
    waits 0x001F
    ldr r0, =CTRL_BASE
    CONTROL(r0)
    slot

    waits 0x0094                        @ the slot is the ARM7's
    signal 1
    await 1
    waits 0x0014                        @ and back
    signal 2
    await 2
    done
#else
main7:
    await 1
    slot
    signal 1
    await 2
    slot
    signal 2
    done
#endif
