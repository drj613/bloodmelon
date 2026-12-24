#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes a complete package: ../cpu-tight's line A on the chosen memory layout.

    ./make.py OUTDIR [--layout a|b1|b|d|e] [--requires every|entry] [--hooks | --oracle]
              [--plant NAME]

`--oracle` adds the hooks and a second count of the hits, for checking (run.sh).

`--plant` leaves something out on purpose, to show what a check catches: a plant of
../cpu-tight, or `load_time`, the control for `--rederive` (with `--hooks`).

Build OUTDIR with `BLOOD_QUERY_V2_COLD=1 blood build --release --lto thin`. OUTDIR is
replaced.
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TIGHT = os.path.join(HERE, "..", "cpu-tight")
CPU = os.path.join(HERE, "..", "cpu")
sys.dont_write_bytecode = True
sys.path.insert(0, CPU)
sys.path.insert(1, HERE)

from variants import Tree  # noqa: E402

import hooks  # noqa: E402
import layout  # noqa: E402

LINE_A = ["--lean", "al,window", "--data"]


def load_time(tree):
    """A derived value wrong from the state load on: main RAM's per-page ARM9 code times."""
    load = "    set_code7(mut m, c7.code_cycles, (c7.cpsr & FLAG_T) != 0u32)\n"
    tree.sub("state.blood", load, load + "    for i in 0x2000u64..0x2400u64 {\n"
             "        let k: u64 = i * 4u64\n"
             "        m.mt9[k] = if m.mt9[k] == 3u8 { 5u8 } else { 3u8 }\n    }\n")


def generate(out, kind, plant=None, stated="every", hooked=False, oracle=False):
    extra = ["--plant", plant] if plant and plant != "load_time" else []
    subprocess.run([sys.executable, "-B", os.path.join(TIGHT, "make.py"), out, *LINE_A, *extra], check=True)
    tree = Tree(out)
    if hooked or oracle:
        hooks.apply(tree, oracle)
    if plant == "load_time":
        load_time(tree)
    layout.apply(tree, kind, stated)
    with open(os.path.join(out, ".variant"), "w") as f:
        f.write(" ".join(sys.argv[2:]) + "\n")
    return tree


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out")
    p.add_argument("--layout", default="b", choices=["a", "b1", "b", "d", "e"])
    p.add_argument("--requires", default="every", choices=["every", "entry"])
    p.add_argument("--hooks", action="store_true", help="add execute hooks (hooks.py)")
    p.add_argument("--oracle", action="store_true", help="hooks, plus a second count of the hits")
    p.add_argument("--plant", help="a plant of ../cpu-tight, or load_time")
    args = p.parse_args()
    out = os.path.abspath(args.out)
    assert out not in (HERE, os.path.abspath(TIGHT), os.path.abspath(CPU))
    generate(out, args.layout, args.plant, args.requires, args.hooks, args.oracle)


if __name__ == "__main__":
    main()
