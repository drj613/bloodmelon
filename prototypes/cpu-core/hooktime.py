#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What hooks cost: `bench` of each case with the plain build, then the hooks build with no hook
and with 1, 10 and 100 hooks, never hit and hit 1 % of instructions, all in turn.

    hooktime.py CASES OUTDIR ROUNDS NAME=BINARY... HOOKS=BINARY

CASES as for hooktest.sh. Every NAME is timed without hooks; `HOOKS` names the hooks build.
Prints, per configuration and case: x86 instructions and cycles (least, median) a guest
instruction, and the share of instructions that stopped.
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    cases_file, out, rounds, *bins = sys.argv[1:]
    os.makedirs(out, exist_ok=True)
    with open(cases_file) as f:
        cases = [line.split() for line in f if line.strip()]
    bins = dict(b.split("=", 1) for b in bins)
    hooked = bins.pop("HOOKS")
    configs = [(name, path, None) for name, path in bins.items()] + [("none", hooked, None)]
    specs = {}
    for percent in (0, 1):
        for n in (1, 10, 100):
            label = f"{n}{' hit' if percent else ''}"
            configs.append((label, hooked, label))
            for i, case in enumerate(cases):
                specs[label, i] = os.path.join(out, f"{i}.{n}.{percent}")
                said = subprocess.run(
                    [sys.executable, "-I", "-B", os.path.join(HERE, "hookcheck.py"), "time", case[4],
                     specs[label, i], str(n), str(percent)], capture_output=True, text=True, check=True)
                print(f"case {i + 1}: {said.stdout.strip()}")
    got = {}
    for _ in range(int(rounds)):
        for i, (state, log, _, bios, _, _, frames) in enumerate(cases):
            for label, path, spec in configs:
                extra = ["--hooks", specs[spec, i]] if spec else []
                said = subprocess.run(["nice", "-n", "19", path, "bench", state, log, frames, bios, *extra],
                                      capture_output=True, text=True, check=True).stdout
                v = {k: int(x) for k, x in (w.split("=") for w in said.split() if "=" in w)}
                guest = v["arm9"] + v["arm7"]
                got.setdefault((label, i), []).append(
                    (v["cycles"] / guest, v["instr"] / guest, v.get("hits", 0) / guest))
    print("per configuration and case: instructions, least cycles (median), stops")
    for label, _, _ in configs:
        row = []
        for i in range(len(cases)):
            runs = got[label, i]
            cycles = sorted(r[0] for r in runs)
            row.append(f"{min(r[1] for r in runs):6.1f} {cycles[0]:5.1f} ({cycles[len(cycles) // 2]:5.1f}) "
                       f"{100 * runs[0][2]:4.2f}%")
        print(f"{label:8}", " | ".join(row))


if __name__ == "__main__":
    main()
