#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sums up run.sh's interleaved timing rounds.

    rounds.py FILE [--json]

FILE holds meas.sh's lines, each prefixed with the round and the binary. For every binary and
case: instructions and branch misses per guest instruction from the last round, the least and
the median cycles over the rounds.
"""
import json
import os
import re
import statistics
import sys


def read(path):
    out = {}
    with open(path) as f:
        for line in f:
            parts = line.split(None, 3)
            if len(parts) < 4:
                continue
            _, binary, case, rest = parts
            v = {k: float(x) for k, x in re.findall(r"([\w/]+)=\s*([\d.]+)", rest)}
            out.setdefault(os.path.basename(binary), {}).setdefault(case, []).append(v)
    return {
        b: {
            case: {
                "instr": runs[-1]["x86i/guest"],
                "cycles": min(r["cyc/guest"] for r in runs),
                "cycles_median": statistics.median(r["cyc/guest"] for r in runs),
                "brmiss": runs[-1]["brmiss/guest"],
                "rounds": len(runs),
            }
            for case, runs in cases.items()
        }
        for b, cases in out.items()
    }


def main():
    data = read(sys.argv[1])
    if "--json" in sys.argv:
        print(json.dumps(data, indent=1))
        return
    for binary, cases in data.items():
        cells = "  ".join(f"{c['instr']:6.1f} {c['cycles']:5.1f} ({c['cycles_median']:5.1f})" for c in cases.values())
        print(f"{binary:10} {cells}")
    print("columns, per case: x86 instructions, least cycles (median), per guest instruction; cases:",
          ", ".join(next(iter(data.values()))))


if __name__ == "__main__":
    main()
