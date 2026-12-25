#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Puts one error at a time into a copy of core/render2d and checks that the vector
files catch it. Exit status 1 if one goes unnoticed."""

import argparse
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True  # keep __pycache__ out of the source tree
import run

# name: file, text, replacement
PLANTS = {
    "priority order": ("line.blood",
        "let bg: u32 = 3 - n",
        "let bg: u32 = n"),
    "window mask": ("line.blood",
        "window_range(e.win1_coords, e.win1_active, e.win_cnt[1], mut mask)",
        "window_range(e.win1_coords, e.win1_active, e.win_cnt[0], mut mask)"),
    "affine step": ("engine.blood",
        "e.bg_yref[i] = e.bg_yref[i] + e.bg_rot_d[i].to_i32()",
        "e.bg_yref[i] = e.bg_yref[i] + e.bg_rot_c[i].to_i32()"),
    "palette bank": ("background.blood",
        "let bank: u32 = palette_base + ((entry & 0xF000) >> 7)",
        "let bank: u32 = palette_base + ((entry & 0x7000) >> 7)"),
    "mosaic": ("line.blood",
        "next = i + size.to_u64() + 1",
        "next = i + size.to_u64() + 2"),
    "blending": ("color.blood",
        "let r: u32 = ((a & 0x3F) * eva + (b & 0x3F) * evb + 0x8) >> 4",
        "let r: u32 = ((a & 0x3F) * eva + (b & 0x3F) * evb) >> 4"),
    "sprite limit": ("sprites.blood",
        "objects.count += 1\n",
        "objects.count += 1\n        if objects.count == 64 { break }\n"),
    "capture": ("output.blood",
        "(ra * weight_a + (b & 0x1F) * weight_b + 8) >> 4",
        "(ra * weight_a + (b & 0x1F) * weight_b) >> 4"),
    "capture bank A": ("output.blood",
        "if (control.lcdc_map & (1u32 << bank)) == 0 { return .None }",
        "if (control.lcdc_map & 0xE & (1u32 << bank)) == 0 { return .None }"),
    "3D on engine B": ("line.blood",
        "if e.num == 0 && (e.disp_cnt & 0x8) != 0 {",
        "if (e.disp_cnt & 0x8) != 0 {"),
}


def plant(name: str, work: Path, vectors: list) -> str:
    """Returns the first difference the checker reports, or an empty string."""
    file, text, replacement = PLANTS[name]

    def edit(tree: Path) -> None:
        target = tree / "render2d" / file
        source = target.read_text()
        if source.count(text) != 1:
            sys.exit(f"plant '{name}': '{text.strip()}' must occur once in {file}; "
                     "update PLANTS in plants.py")
        target.write_text(source.replace(text, replacement))

    checker = run.build(work / name.replace(" ", "-"), edit)
    result = subprocess.run([str(checker), *vectors], stdin=subprocess.DEVNULL,
                            capture_output=True, text=True)
    if result.returncode == 0:
        return ""
    if result.returncode != 1:
        sys.exit(f"plant '{name}': the checker failed with status {result.returncode}: "
                 f"{result.stderr.strip()}")
    return result.stdout.splitlines()[0]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the builds")
    parser.add_argument("--jobs", type=int, default=2, help="plants built and run at once")
    parser.add_argument("vectors", nargs="+", help="vector files")
    args = parser.parse_args()
    missed = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        found = pool.map(lambda name: plant(name, args.work.resolve(), args.vectors), PLANTS)
        for name, first in zip(PLANTS, found):
            print(f"{name}: {first or 'NOT CAUGHT'}")
            missed += not first
    print(f"{len(PLANTS) - missed} of {len(PLANTS)} caught")
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
