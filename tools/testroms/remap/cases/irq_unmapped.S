@ SPDX-License-Identifier: GPL-3.0-or-later
@ A VBlank interrupt whose vector is in unmapped memory: ITCM is off, so 0x18 reads 0 and
@ the ARM9 runs on through unmapped memory. With FROM_HALT it is halted when it comes.
#include "common.h"

#ifdef ARM9
main9:
    ldr r0, =CTRL_BASE - CTRL_ITCM
    CONTROL(r0)
    ldr r1, =0x04000000
    mov r0, #8
    strh r0, [r1, #4]               @ DISPSTAT: VBlank interrupt
    mov r0, #1
    str r0, [r1, #0x208]            @ IME
    str r0, [r1, #0x210]            @ IE: VBlank
    ldr r12, =0x600D0009
    str r12, [r11, #0x3FC]          @ done
    msr cpsr_c, #0x1F
#ifdef FROM_HALT
    mcr p15, 0, r0, c7, c0, 4
#endif
1:  b 1b
#else
main7:
    done
#endif
