@ SPDX-License-Identifier: GPL-3.0-or-later
@ Read and write the same bank, wrap the last bank, then unmap a source and a destination.
@ frames: 12

#include "capture.h"

#ifdef ARM9
main9:
    start_captures
    to_line 192
    poke IO, SCENE_DISPCNT | VRAM_BLOCK(2)
    set16 IO + 0x6C, 0x400C         @ brighten the screen without changing the captured line
    poke CAPCNT, WHOLE | EQUAL_PARTS | BANK(2)
    to_line 192
    set16 IO + 0x6C, 0x800C         @ darken it
    poke CAPCNT, ENABLE | SIZE(0) | OFFSET(1) | EQUAL_PARTS | BANK(2)
    to_line 192
    poke CAPCNT, ENABLE | SIZE(0) | SOURCE_B | BANK(3)
    to_line 192
    poke CAPCNT, WHOLE | SOURCE_B | OFFSET(3) | BANK(3)
    to_line 192
    poke IO, SCENE_DISPCNT | VRAM_BLOCK(0)     @ bank A belongs to the backgrounds
    poke CAPCNT, WHOLE | SOURCE_B | BANK(3)
    to_line 192
    poke CAPCNT, WHOLE | EQUAL_PARTS | BANK(3)
    to_line 192
    poke CAPCNT, WHOLE | BANK(0)
    to_line 192
    finish
    fill_code
#else
main7:
    done
#endif
