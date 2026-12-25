@ SPDX-License-Identifier: GPL-3.0-or-later
@ Cache and write buffer bits changed with the unit off and on. They only move the access
@ times, which the replay compares at every report.
#include "common.h"

#define R1_PAGE  (VICTIM + 0x17)
#define R2_PAGE  (ROUTINES + 0x17)

#ifdef ARM9
    .macro data_cache value
    mov r0, #\value
    DATA_CACHE(r0)
    .endm

    .macro code_cache value
    mov r0, #\value
    CODE_CACHE(r0)
    .endm

    .macro write_buf value
    mov r0, #\value
    WRITE_BUF(r0)
    .endm

    .macro control value
    ldr r0, =\value
    CONTROL(r0)
    .endm

    @ two loads, two stores and a call, then a report
    .macro touch
    ldr r2, =VICTIM
    ldr r3, [r2]
    ldr r3, [r2, #4]
    ldmia r2, {r3-r6}
    str r3, [r2, #8]
    stmia r2, {r3-r4}
    tell r3
    run ROUTINES, 9
    .endm

    .macro all_bits
    data_cache 0x02
    touch
    code_cache 0x04
    touch
    write_buf 0x02
    touch
    data_cache 0x00
    touch
    code_cache 0x00
    touch
    data_cache 0x02
    code_cache 0x04
    .endm

main9:
    routine ROUTINES, 9
    ldr r0, =R1_PAGE
    REGION(1, r0)
    ldr r0, =R2_PAGE
    REGION(2, r0)

    @ unit off: nothing may change
    control CTRL_BASE + CTRL_DCACHE + CTRL_ICACHE
    touch
    all_bits
    touch

    @ unit on, with the caches the bits ask for
    control CTRL_BASE + CTRL_PU + CTRL_DCACHE + CTRL_ICACHE
    touch
    all_bits
    touch
    pool

    @ the two cache enable bits, one at a time, then the unit
    control CTRL_BASE + CTRL_PU + CTRL_ICACHE
    touch
    control CTRL_BASE + CTRL_PU + CTRL_DCACHE
    touch
    control CTRL_BASE + CTRL_PU
    touch
    control CTRL_BASE + CTRL_PU + CTRL_DCACHE + CTRL_ICACHE
    touch
    control CTRL_BASE + CTRL_DCACHE + CTRL_ICACHE
    touch
    control CTRL_BASE
    touch
    done
#else
main7:
    done
#endif
