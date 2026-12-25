#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plants one error at a time in core/geometry and requires the vectors to catch each."""

import argparse
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True

from run import build, run

# (what, file, text, the wrong text)
ERRORS = [
    ("matrix multiply rounds", "matrix.blood",
     "m[c * 4 + r] = (sum >> 12).to_i32()", "m[c * 4 + r] = ((sum + 0x800) >> 12).to_i32()"),
    ("scale leaves the clip matrix stale", "matrix.blood",
     "scale(mut g.pos_matrix, x, y, z)\n        g.clip_matrix_dirty = true",
     "scale(mut g.pos_matrix, x, y, z)"),
    ("specular level off by one", "lighting.blood",
     "shine = ((square * g.spec_recip[l]) >> 8) - 512",
     "shine = ((square * g.spec_recip[l]) >> 8) - 511"),
    ("specular reciprocal divides by zero", "lighting.blood",
     "if den == 0 { 0 } else { (1i32 << 18) / den }",
     "if den == 0 { 1i32 << 18 } else { (1i32 << 18) / den }"),
    ("specular reciprocal negates before the sign extension", "lighting.blood",
     "-((row[2] << 9) >> 21) + 512", "(((-row[2]) << 9) >> 21) + 512"),
    ("specular square not cut to 10 bits", "lighting.blood",
     "((half * half) >> 10) & 0x3FF", "((half * half) >> 10) & 0x7FF"),
    ("a vertex on a plane clipped as outside", "clip.blood",
     "v.position[axis] > v.position[3] } else", "v.position[axis] >= v.position[3] } else"),
    ("viewport height not cut to 8 bits", "command.blood",
     "(y0 - y1 + 1) & 0xFF]", "(y0 - y1 + 1) & 0x1FF]"),
    ("strip shares the wrong edge", "polygon.blood",
     "(2u64, 1u64)", "(1u64, 2u64)"),
    ("sort ignores the top Y", "vblank.blood",
     "(ram.polygons[at].sort_key.to_u64() << 32)",
     "((ram.polygons[at].sort_key.to_u64() >> 8) << 32)"),
    ("vertex slot one cycle short", "pipeline.blood",
     "        n = 9\n", "        n = 8\n"),
]


def plant(number: int, work: Path, vectors: list[str]) -> bool:
    """Builds the engine with one error and says whether the vectors catch it."""
    what, name, old, new = ERRORS[number]
    checker = build(work / str(number), (name, old, new))
    result = run(checker, vectors, capture_output=True, text=True)
    lines = result.stdout.strip().splitlines() or ["no output"]
    # a trap counts as caught only if it is reported, so require a counted difference
    if result.returncode == 1 and lines[-1].endswith("files differ"):
        print(f"caught  {what}: {lines[-1]}; first {lines[0].split('/')[-1]}", flush=True)
        return True
    print(f"MISSED  {what}: {lines[-1]}", flush=True)
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the builds")
    parser.add_argument("--jobs", type=int, default=2, help="errors tried at once (default 2)")
    parser.add_argument("vectors", nargs="+", help="constructed vector files")
    args = parser.parse_args()
    work = args.work.resolve()
    with ThreadPoolExecutor(args.jobs) as pool:
        caught = list(pool.map(lambda number: plant(number, work, args.vectors),
                               range(len(ERRORS))))
    return 0 if all(caught) else 1


if __name__ == "__main__":
    sys.exit(main())
