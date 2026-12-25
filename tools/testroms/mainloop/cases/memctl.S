@ SPDX-License-Identifier: GPL-3.0-or-later
@ POSTFLG, EXMEMCNT, WRAMCNT, WIFIWAITCNT, POWCNT1, POWCNT2 and BIOSPROT: what a write of
@ each width keeps, read back by each width.

#include "mainloop.h"

#define EXMEMCNT    IO + 0x204
#define WIFIWAITCNT IO + 0x206
#define WRAMCNT     IO + 0x247
#define POSTFLG     IO + 0x300
#define POWCNT      IO + 0x304
#define BIOSPROT    IO + 0x308

    .macro show_at addr
    peek \addr
    peek16 \addr
    peek8 \addr
    .endm

#ifdef ARM9
main9:
    show_at POSTFLG
    poke8 POSTFLG, 0xFE             @ bits 0 and 1 are kept, and bit 0 stays set
    show_at POSTFLG
    poke16 POSTFLG, 0x0000
    show_at POSTFLG
    poke POSTFLG, 0x00000002        @ a 32-bit write does nothing
    show_at POSTFLG
    await 1                         @ the ARM7 has set its bits of EXMEMCNT
    poke16 EXMEMCNT, 0xFFFF
    peek16 EXMEMCNT
    poke8 EXMEMCNT, 0x00
    peek16 EXMEMCNT
    peek8 EXMEMCNT
    signal 1
    await 2
    poke16 EXMEMCNT, 0x0000
    peek16 EXMEMCNT
    signal 2
    pool
    peek8 WRAMCNT
    poke8 WRAMCNT, 0x01
    peek8 WRAMCNT
    poke8 WRAMCNT, 0x03
    peek8 WRAMCNT
    poke8 WRAMCNT, 0xFF             @ all eight bits read back
    peek8 WRAMCNT
    show_at POWCNT
    poke POWCNT, 0xFFFFFFFF
    show_at POWCNT
    poke16 POWCNT, 0x0000
    show_at POWCNT
    poke8 POWCNT, 0xFF              @ a byte write does nothing
    show_at POWCNT
    poke POWCNT, 0x820B             @ the 3D geometry engine without the rendering engine
    poke POWCNT, 0x820F
    show_at POWCNT
    finish
#else
main7:
    show_at POSTFLG
    poke8 POSTFLG, 0x00             @ only code in the BIOS may write it
    poke16 POSTFLG, 0x0000
    show_at POSTFLG
    peek BIOSPROT
    peek16 BIOSPROT
    poke BIOSPROT, 0x00005679       @ taken only while the register is 0
    peek BIOSPROT
    poke16 BIOSPROT, 0x2468
    peek BIOSPROT
    pool
    poke16 EXMEMCNT, 0xFFFF         @ bits 0 to 6 are the ARM7's own
    poke EXMEMCNT, 0                @ only a 16-bit access reaches the register
    poke8 EXMEMCNT, 0x00
    show_at EXMEMCNT
    signal 1
    await 1
    peek16 EXMEMCNT                 @ the ARM9's write leaves bits 0 to 6
    signal 2
    await 2
    peek16 EXMEMCNT
    pool
    show_at POWCNT
    peek16 WIFIWAITCNT              @ reads 0 while the Wi-Fi is off
    poke POWCNT, 0x00000003
    show_at POWCNT
    peek16 WIFIWAITCNT
    poke16 WIFIWAITCNT, 0x0015
    poke8 WIFIWAITCNT, 0x2A         @ a byte access reads 0 and writes nothing
    peek8 WIFIWAITCNT
    peek16 WIFIWAITCNT
    poke16 POWCNT, 0xFFFD           @ bits 0 and 1 are kept
    poke16 WIFIWAITCNT, 0x003F      @ ignored while the Wi-Fi is off
    poke8 POWCNT, 0x02              @ a byte write does nothing
    show_at POWCNT
    poke16 POWCNT, 0x0003
    peek16 WIFIWAITCNT
    poke16 POWCNT, 0x0001
    done
#endif
