#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Puts one error at a time into a copy of the VRAM code and checks that the vector
files catch it. Exit status 1 if one goes unnoticed."""

import argparse
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True  # keep __pycache__ out of the source tree
import run

STAT = "    if cd { v.stat = v.stat & (~(1u32 << (bank - 2u32))).to_u8() }\n"
UNCHANGED = "    if old == cnt { return }\n"

# The blocks of an entry a view looked at, gathered for the plant that clears only those.
SHOWN = """        for n in 0u32..s.blocks / 16u32 {
            let from: u32 = banks
            while from != 0u32 {
                let b: u32 = from.trailing_zeros()
                let at: u32 = (i * s.blocks + n * 16u32) & (bank_mask(b) >> 9u32)
                shown[(b * 4u32 + (at >> 6u32)).to_u64()] |= 0xFFFFu64 << (at & 63u32)
                from &= from - 1u32
            }
        }
"""

FORGOTTEN = "    v.seen = [0x8000u16; 86]\n    v.moved = 0x3FFu32\n"
POWER = "1u32 << 9u32 } else { 1u32 << 1u32 })) != 0u32\n"
WRITTEN = "written_blocks(v, banks, at) & all"

# name: (file, text, replacement) for each edit
PLANTS = {
    # one quirk of the reference each
    "a view forgets only the blocks it showed": [
        ("check/vram_views.blood", "    let changed: bool = false\n",
         "    let changed: bool = false\n    let shown: [u64; 36] = [0u64; 36]\n"),
        ("check/vram_views.blood", "        used |= banks\n", "        used |= banks\n" + SHOWN),
        ("check/vram_views.blood", "v.dirty[b * 4u64 + w] = 0u64",
         "v.dirty[b * 4u64 + w] &= ~shown[b * 4u64 + w]"),
    ],
    "VRAMSTAT keeps its bit on an unchanged write": [
        ("check/vram.blood", STAT + UNCHANGED, UNCHANGED + STAT),
    ],
    "a capture mark stays in its bank": [
        ("render2d/output.blood", ".Some(bank * 256 + (address >> 8))",
         ".Some(bank * 256 + ((address & 0xFFFF) >> 8))"),
    ],
    "one bank of several takes a write": [
        ("check/vram.blood",
         "        mark_written(mut v, b, offset)\n        left &= left - 1u32\n",
         "        mark_written(mut v, b, offset)\n        left = 0u32\n"),
    ],
    "a remap refreshes every view": [
        ("check/vram.blood", UNCHANGED, UNCHANGED + FORGOTTEN),
    ],
    "overlapped OBJ extended palettes read as their OR": [
        ("check/vram_views.blood", "(banks & 0x30u32) << 1u32", "banks"),
    ],
    "a load keeps what the views last saw": [
        ("check/vram_views.blood", FORGOTTEN, "    v.moved = 0x3FFu32\n"),
    ],
    # one each in mapping, 8-bit writes, mirroring, the LCDC gap and power
    "F and G step by 32 KiB": [
        ("check/vram.blood", "((ofs & 2u32) << 1u32)", "(ofs & 2u32)"),
    ],
    "the ARM9 writes bytes": [
        ("check/vram.blood", "    if size == 1u32 { return }\n", ""),
    ],
    "the LCDC area is not mirrored": [
        ("check/vram.blood",
         "addr & 0xF_FFFFu32\n        if offset.to_u64() >= VRAM_LEN { return 0u32 }",
         "addr & 0x7F_FFFFu32\n        if offset.to_u64() >= VRAM_LEN { return 0u32 }"),
    ],
    "the LCDC area past the banks takes writes": [
        ("check/vram.blood", "        if offset.to_u64() >= VRAM_LEN { return }\n",
         "        if offset.to_u64() >= VRAM_LEN {\n"
         "            ar.b[VRAM] = 0xFFu8\n            return\n        }\n"),
    ],
    "palettes and OAM need the LCD enable bit of POWCNT1": [
        ("check/vram.blood", POWER, POWER.rstrip() + " && (powcnt1 & 1u32) != 0u32\n"),
    ],
    # the two marks that tell a view it has something to copy
    "a bank leaving a view goes unnoticed": [
        ("check/vram.blood", "    v.moved |= to.views\n", "    if mapped { v.moved |= to.views }\n"),
    ],
    "an LCDC write does not mark its bank written": [
        ("check/vram.blood", "        v.written |= lcdc\n", ""),
    ],
    # parts of a palette that only a copy of written blocks reaches
    "an overlapped palette copies the writes of its lowest bank only": [
        ("check/vram_views.blood", WRITTEN,
         "written_blocks(v, if view_id == VIEW_ABG_EXT_PAL || view_id == VIEW_TEX_PAL "
         "{ banks & (0u32 - banks) } else { banks }, at) & all"),
    ],
    "the last block of engine B's OBJ extended palette is not copied": [
        ("check/vram_views.blood", WRITTEN,
         WRITTEN + " & (if view_id == VIEW_BOBJ_EXT_PAL { 0x7FFFu64 } else { all })"),
    ],
    "one run of written blocks of engine A's OBJ extended palette is copied": [
        ("check/vram_views.blood", "            found = true\n",
         "            found = true\n            if view_id == VIEW_AOBJ_EXT_PAL { break }\n"),
    ],
}


def plant(name: str, work: Path, vectors: list) -> str:
    """Returns the first difference the checker reports, or an empty string."""

    def edit(tree: Path) -> None:
        for file, text, replacement in PLANTS[name]:
            target = tree / file
            source = target.read_text()
            if source.count(text) != 1:
                sys.exit(f"plant '{name}': '{text.strip()}' occurs {source.count(text)} times "
                         f"in {file}, not once; update PLANTS in plants.py")
            target.write_text(source.replace(text, replacement))

    checker = run.build(work / name.replace(" ", "-"), edit)
    result = subprocess.run([str(checker), *vectors], stdin=subprocess.DEVNULL,
                            capture_output=True, text=True)
    if result.returncode == 0:
        return ""
    if result.returncode != 1:
        sys.exit(f"plant '{name}': the checker failed with status {result.returncode}: "
                 f"{result.stderr.strip()}")
    return next(line for line in result.stdout.splitlines() if " is " in line)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the builds")
    parser.add_argument("--jobs", type=int, default=1, help="plants built and run at once")
    parser.add_argument("vectors", type=Path, nargs="+", help="vector files")
    args = parser.parse_args()
    vectors = [str(v.resolve()) for v in args.vectors]
    missed = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        found = pool.map(lambda name: plant(name, args.work.resolve(), vectors), PLANTS)
        for name, first in zip(PLANTS, found):
            print(f"{name}: {first or 'NOT CAUGHT'}", flush=True)
            missed += not first
    print(f"{len(PLANTS) - missed} of {len(PLANTS)} caught")
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
