#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the hooks against `refcore trace --text`, which records every instruction's
registers before it runs.

    hookcheck.py spec TRACE XSPEC WSPEC     write a spec of execute hooks and one of watches
    hookcheck.py exec TRACE XSPEC HITS      the execute hits are the traced lines at those addresses
    hookcheck.py watch TRACE LOG HITS       the watch hits are the accesses the traced
                                            instructions make, and the log's device writes

The accesses are worked out here from the opcode and the registers, not by the core's code.
A value is compared where the trace gives it: every store, except a base register or a user
bank register in a block store. Data aborts are not handled.
"""
import random
import struct
import sys


def instructions(path):
    with open(path) as f:
        for line in f:
            p = line.split()
            yield int(p[0]), int(p[1]), int(p[3], 16), int(p[4], 16), [int(x, 16) for x in p[5:21]], int(p[21], 16), line


def passes(cpsr, cond):
    n, z, c, v = (cpsr >> 31) & 1, (cpsr >> 30) & 1, (cpsr >> 29) & 1, (cpsr >> 28) & 1
    return (z, 1 - z, c, 1 - c, n, 1 - n, v, 1 - v, c and not z, not c or z, n == v, n != v,
            not z and n == v, z or n != v, 1, 0)[cond]


def offset_register(op, r, cpsr):
    value, kind, amount = r[op & 15], (op >> 5) & 3, (op >> 7) & 31
    if kind == 0:
        return (value << amount) & 0xFFFFFFFF
    if kind == 1:
        return value >> amount if amount else 0
    if kind == 2:
        signed = value - (1 << 32) if value >> 31 else value
        return (signed >> (amount or 31)) & 0xFFFFFFFF
    if amount:
        return ((value >> amount) | (value << (32 - amount))) & 0xFFFFFFFF
    return (value >> 1) | (((cpsr >> 29) & 1) << 31)


def access(tag, addr, size, value=None):
    addr &= 0xFFFFFFFF & ~(size - 1)
    if value is not None:
        value &= (1 << (8 * size)) - 1
    return tag, addr, size, value


def block(load, start, regs, r, known):
    out = []
    for k, reg in enumerate(regs):
        value = None if load or not known(reg) else r[reg]
        out.append(access("r" if load else "w", start + 4 * k, 4, value))
    return out


def arm(cpu, op, r, cpsr):
    cond = op >> 28
    if cond == 15 or not passes(cpsr, cond):
        return []
    rn, rd = (op >> 16) & 15, (op >> 12) & 15
    stored = lambda reg: (r[reg] + (4 if reg == 15 else 0)) & 0xFFFFFFFF
    pre, up, load = op & (1 << 24), op & (1 << 23), op & (1 << 20)
    if (op >> 26) & 3 == 1:
        if op & (1 << 25) and op & 16:
            return []
        off = offset_register(op, r, cpsr) if op & (1 << 25) else op & 0xFFF
        addr = (r[rn] + (off if up else -off)) if pre else r[rn]
        size = 1 if op & (1 << 22) else 4
        return [access("r", addr, size) if load else access("w", addr, size, stored(rd))]
    if (op >> 25) & 7 == 4:
        regs = [i for i in range(16) if op & (1 << i)]
        n = len(regs)
        if not n:
            return []
        base = r[rn]
        start = base + (4 if pre else 0) if up else base - 4 * n + (0 if pre else 4)
        user = bool(op & (1 << 22))
        known = lambda reg: reg != rn and not (user and reg >= 8 and reg != 15)
        values = list(r)
        values[15] = stored(15)
        return block(load, start, regs, values, known)
    if (op & 0x0FB00FF0) == 0x01000090:
        size = 1 if op & (1 << 22) else 4
        return [access("r", r[rn], size), access("w", r[rn], size, r[op & 15])]
    if (op >> 25) & 7 == 0 and op & 0x90 == 0x90 and (op >> 5) & 3:
        off = ((op >> 4) & 0xF0) | (op & 15) if op & (1 << 22) else r[op & 15]
        addr = (r[rn] + (off if up else -off)) if pre else r[rn]
        kind = (op >> 5) & 3
        if load:
            return [access("r", addr, 1 if kind == 2 else 2)]
        if kind == 1:
            return [access("w", addr, 2, stored(rd))]
        if cpu == 7:
            return []
        first = rd & ~1
        if kind == 2:
            return [access("r", addr, 4), access("r", (addr & ~3) + 4, 4)]
        return [access("w", addr, 4, r[first]), access("w", (addr & ~3) + 4, 4, stored(first + 1))]
    return []


def thumb(op, r):
    rd, rb, ro = op & 7, (op >> 3) & 7, (op >> 6) & 7
    if op >> 11 == 0b01001:
        return [access("r", (r[15] & ~2) + 4 * (op & 255), 4)]
    if op >> 12 == 0b0101:
        addr, kind = r[rb] + r[ro], (op >> 9) & 7
        size = (4, 2, 1, 1, 4, 2, 1, 2)[kind]
        return [access("w", addr, size, r[rd]) if kind < 3 else access("r", addr, size)]
    if op >> 13 == 0b011:
        size = 1 if op & 0x1000 else 4
        addr = r[rb] + size * ((op >> 6) & 31)
        return [access("r", addr, size) if op & 0x800 else access("w", addr, size, r[rd])]
    if op >> 12 == 0b1000:
        addr = r[rb] + 2 * ((op >> 6) & 31)
        return [access("r", addr, 2) if op & 0x800 else access("w", addr, 2, r[rd])]
    if op >> 12 == 0b1001:
        reg, addr = (op >> 8) & 7, r[13] + 4 * (op & 255)
        return [access("r", addr, 4) if op & 0x800 else access("w", addr, 4, r[reg])]
    regs = [i for i in range(8) if op & (1 << i)]
    if op & 0xF600 == 0xB400:
        load = bool(op & 0x800)
        if op & 0x100:
            regs.append(15 if load else 14)
        if not regs:
            return []
        start = r[13] if load else r[13] - 4 * len(regs)
        return block(load, start, regs, r, lambda reg: True)
    if op >> 12 == 0b1100:
        base = (op >> 8) & 7
        return block(bool(op & 0x800), r[base], regs, r, lambda reg: reg != base)
    return []


def spec(trace, xspec, wspec):
    seen = {9: {}, 7: {}}
    for _, cpu, pc, *_ in instructions(trace):
        seen[cpu][pc] = seen[cpu].get(pc, 0) + 1
    rng = random.Random(1)
    with open(xspec, "w") as f:
        for cpu, pcs in seen.items():
            ordered = sorted(pcs, key=lambda p: -pcs[p])
            chosen = set(ordered[:3]) | set(rng.sample(ordered, min(100, len(ordered))))
            for pc in sorted(chosen):
                f.write(f"x {cpu} {pc:X}\n")
    with open(wspec, "w") as f:
        f.write("r 0 100000000\nw 0 100000000\n")


def check_exec(trace, xspec, hits):
    with open(xspec) as f:
        wanted = {(int(p[1]), int(p[2], 16)) for p in (line.split() for line in f)}
    want = {9: [], 7: []}
    for index, cpu, pc, _, _, _, line in instructions(trace):
        if (cpu, pc) in wanted:
            p = line.split()
            want[cpu].append(" ".join(p))
    got = {9: [], 7: []}
    with open(hits) as f:
        for line in f:
            p = line.split()
            if p and p[0].isdigit():
                got[int(p[1])].append(" ".join(p))
    return compare(want, got, "execute hits")


def check_watch(trace, log, hits):
    want = {9: [], 7: []}
    for index, cpu, pc, op, r, cpsr, _ in instructions(trace):
        for tag, addr, size, value in (thumb(op, r) if cpsr & 0x20 else arm(cpu, op, r, cpsr)):
            want[cpu].append((tag, index, pc, addr, size, value))
    got, device = {9: [], 7: []}, []
    with open(hits) as f:
        for line in f:
            tag, cpu, index, pc, addr, size, value = line.split()
            if tag == "d":
                device.append((int(cpu), int(addr, 16), int(size), int(value, 16)))
            else:
                got[int(cpu)].append((tag, int(index), int(pc, 16), int(addr, 16), int(size), int(value, 16)))
    for cpu in (9, 7):
        # the trace may hold fewer or no values: take the core's where the trace has none
        for i, (w, g) in enumerate(zip(want[cpu], got[cpu])):
            if w[5] is None:
                want[cpu][i] = w[:5] + (g[5],)
    ok = compare(want, got, "watch hits")

    with open(log, "rb") as f:
        data = f.read()
    logged = []
    for at in range(40, len(data) - 23, 24):
        kind, cpu, bits, _, addr, _, value = struct.unpack_from("<BBBBIQQ", data, at)
        if kind == 6 and addr >> 24 in (2, 3):
            size = bits // 8
            logged.append((9 if cpu == 0 else 7, addr & ~(size - 1), size, value & ((1 << bits) - 1)))
    print(f"device writes: {len(logged)} in the log, {len(device)} reported, equal: {logged == device}")
    return ok and logged == device


def compare(want, got, what):
    ok = True
    for cpu in (9, 7):
        w, g = want[cpu], got[cpu]
        first = next((i for i, (a, b) in enumerate(zip(w, g)) if a != b), None)
        if first is None and len(w) != len(g):
            first = min(len(w), len(g))
        print(f"{what}, ARM{cpu}: {len(w)} expected, {len(g)} reported, equal: {first is None}")
        if first is not None:
            ok = False
            print(f"  first difference at {first}: expected {w[first] if first < len(w) else None}")
            print(f"  got {g[first] if first < len(g) else None}")
    return ok


def main():
    what, args = sys.argv[1], sys.argv[2:]
    if what == "spec":
        spec(*args)
        return 0
    return 0 if (check_exec if what == "exec" else check_watch)(*args) else 1


if __name__ == "__main__":
    sys.exit(main())
