@ SPDX-License-Identifier: GPL-3.0-or-later
@ The ARM7 turns the console off through the power management chip in the middle of a
@ frame, which leaves both screens black.
@ frames: 3

#include "common.h"
#include "gpu2d.h"
#include "scene.h"

#define SPICNT   0x040001C0
#define SPIDATA  0x040001C2

#ifdef ARM9
main9:
    set_scene
    signal 1
    done

    fill_code
#endif

#ifdef ARM7
main7:
    await 1
    ldr r12, =0x600D0007            @ done: nothing is written once the console is off
    str r12, [r11, #0x3FC]
    past_line 200
    at_line 200
    past_line 200
    at_line 100
    set16 SPICNT, 0x8800            @ on, chip select held, the power management chip
    set16 SPIDATA, 0x00             @ its control register
    ldr r12, =SPICNT
1:  ldrh r0, [r12]
    tst r0, #0x80
    bne 1b
    set16 SPICNT, 0x8000
    set16 SPIDATA, 0x40             @ power off
2:  b 2b
    .ltorg
#endif
