@ SPDX-License-Identifier: GPL-3.0-or-later
@ An LDR the protection unit refuses. The core leaves the destination alone. The reference
@ writes an uninitialised local variable to it, so the value depends on how it was built.
#include "common.h"

#ifdef ARM9
main9:
    ldr r0, =VICTIM + 0x17              @ region 1: 4 KB, no access
    REGION(1, r0)
    ldr r0, =0x33333303
    DATA_PERM(r0)
    ldr r0, =CTRL_BASE + CTRL_PU
    CONTROL(r0)
    ldr r2, =VICTIM
    ldr r3, =0x5EED
    ldr r3, [r2]
    tell r3
    ldr r0, =CTRL_BASE
    CONTROL(r0)
    done
#else
main7:
    done
#endif
