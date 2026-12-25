@ SPDX-License-Identifier: GPL-3.0-or-later
@ The ARM7 owns the GBA slot and changes its own wait states.
#include "common.h"

#define EXMEMCNT 0x04000204
#define GBAROM   0x08000000

#ifdef ARM9
main9:
    ldr r0, =EXMEMCNT
    mov r1, #0x80                       @ the slot is the ARM7's
    strh r1, [r0]
    signal 1
    await 1
    done
#else
main7:
    await 1
    ldr r2, =GBAROM
    ldr r3, [r2]
    tell r3
    ldr r0, =EXMEMCNT
    mov r1, #0x0C
    strh r1, [r0]                       @ faster ROM
    ldr r3, [r2]
    tell r3
    signal 1
    done
#endif
