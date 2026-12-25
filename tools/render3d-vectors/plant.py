#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plants one error at a time in core/render3d and requires the vectors to catch each."""

import argparse
import sys
from pathlib import Path

sys.dont_write_bytecode = True

from run import build, run

# (what, file, text, the wrong text)
ERRORS = [
    ("interpolation", "interpolate.blood",
     "(256u32 - factor).to_u64()], mask: 0xFFFF_FFFF,",
     "(255u32 - factor).to_u64()], mask: 0xFFFF_FFFF,"),
    ("edge rule", "span.blood",
     "let fill_start: bool = fill_all || walk.left.negative || !walk.left.x_major || bottom_left",
     "let fill_start: bool = fill_all || walk.left.negative || bottom_left"),
    ("depth test", "span.blood",
     "                z <= old\n",
     "                z < old\n"),
    ("texture wrap", "shade.blood",
     "(size - 1) - (c & (size - 1))", "size - (c & (size - 1))"),
    ("blending", "shade.blood",
     "r = (r * weight + (destination & 0x3F) * (32 - weight)) >> 5",
     "r = (r * weight + (destination & 0x3F) * (31 - weight)) >> 5"),
    ("shadow", "span.blood",
     "shadows.stencil[slot] |= 0x2", "shadows.stencil[slot] = 0x2"),
    ("antialiasing", "final.blood",
     "let weight: u32 = coverage + 1", "let weight: u32 = coverage"),
    ("polygon order", "raster.blood",
     "let slot: u64 = i & (RENDER_LIST - 1)",
     "let slot: u64 = (r.walk_count - 1 - i) & (RENDER_LIST - 1)"),
]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the builds")
    parser.add_argument("vectors", nargs="+", help="constructed vector files")
    args = parser.parse_args()
    missed = 0
    for what, name, old, new in ERRORS:
        checker = build(args.work.resolve(), (name, old, new))
        result = run(checker, args.vectors, capture_output=True, text=True)
        summary = (result.stdout.strip().splitlines() or ["no output"])[-1]
        # a trap counts as caught only if it is reported, so require a counted difference
        caught = result.returncode == 1 and " differ" in summary and ", 0 differ" not in summary
        missed += not caught
        print(f"{'caught' if caught else 'MISSED'}  {what}: {summary}", flush=True)
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
