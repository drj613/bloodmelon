#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the two replacement BIOS images a direct boot leaves in memory.

    ./bios.py path/to/FreeBIOS_Data.h ROM OUTDIR

The images are the FreeBIOS arrays in melonDS. Direct boot also copies 0x9C bytes of the
cartridge header (at 0xC0) to 0x20 of the ARM9 image, which the game can read back.
"""
import os
import re
import sys


def array(text, name):
    at = text.index(name)
    body = text[text.index("{", at) + 1:text.index("}", at)]
    return bytearray(int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", body))


def main():
    src, rom, out = sys.argv[1:4]
    text = open(src).read()
    arm9 = array(text, "bios_ntr_arm9[]")
    arm7 = array(text, "bios_ntr_arm7[]")
    with open(rom, "rb") as f:
        f.seek(0xC0)
        arm9[0x20:0x20 + 0x9C] = f.read(0x9C)
    arm9 = arm9.ljust(0x1000, b"\0")
    arm7 = arm7.ljust(0x4000, b"\0")
    assert len(arm9) == 0x1000 and len(arm7) == 0x4000, (len(arm9), len(arm7))
    os.makedirs(out, exist_ok=True)
    open(os.path.join(out, "bios9.bin"), "wb").write(arm9)
    open(os.path.join(out, "bios7.bin"), "wb").write(arm7)


if __name__ == "__main__":
    main()
