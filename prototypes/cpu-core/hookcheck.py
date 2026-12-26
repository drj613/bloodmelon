#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The hooks against `refcore trace --text`, which records every instruction's registers
before it runs, and hook lists to time them with.

    hookcheck.py spec TRACE SPEC                the 3 hottest and 100 random addresses a CPU ran
    hookcheck.py check TRACE SPEC ERR           the stops in ERR (`--print-hits`, `--churn`) are
                                                the traced lines at the hooked addresses
    hookcheck.py same REF OUT FRAMES            OUT has FRAMES rows and at least the CPU replay
                                                columns. Every output column must match REF.
    hookcheck.py time TRACE SPEC N PERCENT      N hooks in the busiest 4 KiB page of ARM9 main
                                                RAM, never hit (PERCENT 0), or with PERCENT of
                                                the instructions hit (a hit address that page
                                                cannot supply comes from another)

A stop must happen exactly once per traced execution of a hooked address, with the traced
registers, and say "not run" exactly when the condition fails. `--churn` changes the list at
stops ("C + CPU ADDR" lines); the check follows the list.
"""
import collections
import os
import random
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "cpu"))
sys.dont_write_bytecode = True
from hookcheck import instructions, passes, spec as make_spec  # noqa: E402


def read_spec(path):
    active = {9: set(), 7: set()}
    with open(path) as f:
        for line in f:
            p = line.split()
            active[int(p[1])].add(int(p[2], 16) & ~1)
    return active


def stops(path):
    """Per CPU: every stop, with the changes made while stopped there."""
    out = {9: [], 7: []}
    last = None
    with open(path) as f:
        for line in f:
            p = line.split()
            if not p:
                continue
            if p[0] == "H":
                cpu, count, ts, pc, op = (int(x) for x in p[1:6])
                regs = [int(x) for x in p[6:22]]
                last = {"count": count, "ts": ts, "pc": pc, "op": op, "regs": regs,
                        "cpsr": int(p[22]), "ran": int(p[23]), "changes": []}
                out[cpu].append(last)
            elif p[0] == "C":
                last["changes"].append((p[1], int(p[3])))
    return out


def should_run(cpu, op, cpsr):
    if cpsr & 0x20:
        return 1
    cond = op >> 28
    if cond == 14 or (cpu == 9 and op & 0xFE000000 == 0xFA000000):
        return 1
    return 1 if passes(cpsr, cond) else 0


def check(trace, specfile, err):
    active = read_spec(specfile)
    got = stops(err)
    at = {9: 0, 7: 0}
    counts = collections.Counter()
    for index, cpu, pc, op, regs, cpsr, line in instructions(trace):
        if pc not in active[cpu]:
            continue
        ts = int(line.split()[2])
        k = at[cpu]
        want = {"count": index, "ts": ts, "pc": pc, "op": op, "regs": regs, "cpsr": cpsr,
                "ran": should_run(cpu, op, cpsr)}
        have = got[cpu][k] if k < len(got[cpu]) else None
        if have is None or any(have[key] != want[key] for key in want):
            print(f"stop {k} of ARM{cpu} differs\n  traced  {want}\n  stopped {have}")
            return False
        at[cpu] = k + 1
        counts["stops"] += 1
        counts["not run"] += 1 - want["ran"]
        counts["thumb"] += bool(cpsr & 0x20)
        where = "itcm" if cpu == 9 and pc < 0x02000000 else "main" if pc >> 24 == 2 else "other"
        counts[f"in {where}"] += 1
        for sign, addr in have["changes"]:
            (active[cpu].add if sign == "+" else active[cpu].discard)(addr)
            counts["changes"] += 1
    for cpu in (9, 7):
        if at[cpu] != len(got[cpu]):
            print(f"ARM{cpu}: {len(got[cpu]) - at[cpu]} stops after the trace ends, first {got[cpu][at[cpu]]}")
            return False
    print("equal: " + ", ".join(f"{v} {k}" for k, v in counts.items()))
    return True


def timing_spec(trace, out, n, percent):
    seen = collections.Counter()
    total = 0
    for _, cpu, pc, *_ in instructions(trace):
        total += 1
        if cpu == 9 and pc >> 24 == 2:
            seen[pc] += 1
    pages = collections.Counter()
    for pc, c in seen.items():
        pages[pc >> 12] += c
    page = pages.most_common(1)[0][0]
    rng = random.Random(1)
    chosen = []
    if percent:
        # one address at a time, each the closest to an equal part of what is still missing;
        # from the busiest page, unless that one is over it by a fifth (or, last, under)
        want = total * percent / 100
        have = 0
        while len(chosen) < n and have < want * 0.95:
            each = (want - have) / (n - len(chosen))
            def nearest(addresses):
                return min(addresses, key=lambda p: (abs(seen[p] - each), p))
            free = [p for p in seen if p not in chosen]
            pc = nearest(p for p in free if p >> 12 == page)
            if seen[pc] > each * 1.2 or (len(chosen) == n - 1 and seen[pc] < each * 0.8):
                pc = nearest(free)
            chosen.append(pc)
            have += seen[pc]
    idle = [a for a in range(page << 12, (page << 12) + 0x1000, 4)
            if a not in seen and a + 2 not in seen]
    chosen += rng.sample(idle, n - len(chosen))
    with open(out, "w") as f:
        for pc in sorted(chosen):
            f.write(f"x 9 {pc:X}\n")
    share = 100 * sum(seen[p] for p in chosen) / total
    print(f"page {page << 12:08X}: {100 * pages[page] / total:.1f} % of instructions; "
          f"{n} hooks, {share:.2f} % of instructions hit in the trace, "
          f"{sum(p >> 12 != page for p in chosen)} outside the page")


# Both the CPU prototype and core/nds emit the full CPU replay table.
CPU_COLUMNS = {
    "frame", "arm9_r15", "arm9_cpsr", "arm9_regs", "arm9_bank",
    "arm7_r15", "arm7_cpsr", "arm7_regs", "arm7_bank",
    "mainram", "swram", "wram7", "itcm", "dtcm",
    "arm9_insns_n", "arm9_insns", "arm7_insns_n", "arm7_insns",
}


def frames(path):
    with open(path) as f:
        lines = (line.rstrip("\n").split("\t") for line in f if not line.startswith(("#", "\n")))
        head = next(lines, [])
        columns = set(head)
        if not head or not all(name.strip() for name in head) or len(columns) != len(head):
            raise ValueError("missing, empty or duplicate replay column")
        rows = []
        for fields in lines:
            if len(fields) != len(head):
                raise ValueError("wrong number of replay fields")
            rows.append(dict(zip(head, fields)))
    return columns, rows


def same(ref, out, n):
    try:
        ref_head, want = frames(ref)
        head, got = frames(out)
    except ValueError:
        return False
    return (CPU_COLUMNS <= head <= ref_head and len(got) == n <= len(want)
            and all(g[column] == w[column] for g, w in zip(got, want) for column in head))


def main():
    what, args = sys.argv[1], sys.argv[2:]
    if what == "spec":
        make_spec(args[0], args[1], os.devnull)
    elif what == "time":
        timing_spec(args[0], args[1], int(args[2]), float(args[3]))
    elif what == "same":
        return 0 if same(args[0], args[1], int(args[2])) else 1
    else:
        return 0 if check(*args) else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
