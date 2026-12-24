#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Do two melonDS binaries run the same machine code for the CPU?

Vectors are made with the core built here. This compares its functions with
those of another x86-64 build of the same source (for example a stripped
emulator), so that anything the C++ standard leaves to the compiler is known to
come out the same in both.

    samecode.py OURS THEIRS [--match REGEX] [--list]

OURS needs symbols. THEIRS may be stripped. A function counts as found when its
bytes occur in THEIRS .text with only these ignored: rip-relative
displacements, the targets of jumps and calls that leave the function, and
4-byte values that look like addresses in OURS. Direct calls are then followed:
if the callee was found too, the call in THEIRS must go there.

Not compared: the contents of data the code refers to (jump tables, constants).
"""
import argparse
import re
import subprocess
import sys

DEFAULT = r'melonDS::(ARM|ARMv4|ARMv5)::|melonDS::ARMInterpreter::'


def run(*cmd):
    return subprocess.run(cmd, capture_output=True, text=True, check=True).stdout


def section(path, name):
    for line in run('readelf', '-SW', path).splitlines():
        m = re.search(r'\s%s\s+PROGBITS\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)' % re.escape(name), line)
        if m:
            vaddr, off, size = (int(x, 16) for x in m.groups())
            with open(path, 'rb') as f:
                f.seek(off)
                return vaddr, f.read(size)
    sys.exit('no %s in %s' % (name, path))


def image_range(path):
    loads = [line.split() for line in run('readelf', '-lW', path).splitlines() if line.strip().startswith('LOAD')]
    return (min(int(p[2], 16) for p in loads), max(int(p[2], 16) + int(p[5], 16) for p in loads))


def disassemble(path):
    insns = {}
    for line in run('objdump', '-d', '--insn-width=16', path).splitlines():
        p = line.split('\t')
        if len(p) < 2 or not p[0].endswith(':'):
            continue
        insns[int(p[0][:-1].strip(), 16)] = (bytes.fromhex(p[1].replace(' ', '')), p[2] if len(p) > 2 else '')
    return insns


def functions(path, pattern):
    want = re.compile(pattern)
    out, seen = [], set()
    for line in run('nm', '-S', '--defined-only', '-C', path).splitlines():
        p = line.split(' ', 3)
        if len(p) == 4 and p[2] in 'tTwW' and len(p[1]) == 16 and want.search(p[3]):
            addr = int(p[0], 16)
            if addr not in seen:
                seen.add(addr)
                out.append((addr, int(p[1], 16), p[3]))
    return sorted(out)


def masked(insns, addr, size, image):
    """Bytes of one function, a mask of those that must be equal, and its direct calls."""
    code, mask, calls = bytearray(), bytearray(), []
    a, end = addr, addr + size
    while a < end:
        if a not in insns:
            return None
        raw, asm = insns[a]
        keep = bytearray(b'\x01' * len(raw))

        def drop(value, bytes_=4):
            want = (value & 0xFFFFFFFF).to_bytes(4, 'little')
            for k in range(len(raw) - 4, 0, -1):
                if raw[k:k + 4] == want:
                    keep[k:k + 4] = b'\x00' * 4
                    return True
            return False

        branch = re.match(r'(?:notrack |bnd )?(call|jmp|j[a-z]{1,3})\s+([0-9a-f]+)\b', asm)
        if branch:
            target = int(branch.group(2), 16)
            if branch.group(1) == 'call' or not addr <= target < end:
                drop(target - (a + len(raw)))
            if branch.group(1) in ('call', 'jmp') and len(raw) == 5 and not addr <= target < end:
                calls.append((a - addr, target))
        rip = re.search(r'\(%rip\).*#\s*([0-9a-f]+)', asm)
        if rip and not drop(int(rip.group(1), 16) - (a + len(raw))):
            return None
        for k in range(1, len(raw) - 3):
            if image[0] <= int.from_bytes(raw[k:k + 4], 'little') < image[1]:
                keep[k:k + 4] = b'\x00' * 4
        code += raw
        mask += keep
        a += len(raw)
    return bytes(code), bytes(mask), calls


def find(text, code, mask):
    runs = [(m.start(), m.end()) for m in re.finditer(rb'\x01+', mask)]
    if not runs:
        return []
    start, end = max(runs, key=lambda r: r[1] - r[0])
    anchor = code[start:min(end, start + 64)]
    pattern = b''.join(re.escape(code[i:i + 1]) if mask[i] else b'.' for i in range(len(code)))
    exact = re.compile(pattern, re.DOTALL)
    hits, i = [], text.find(anchor)
    while i >= 0 and len(hits) < 16:
        if i >= start and exact.match(text, i - start):
            hits.append(i - start)
        i = text.find(anchor, i + 1)
    return hits


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('ours')
    ap.add_argument('theirs')
    ap.add_argument('--match', default=DEFAULT, help='regex on demangled names')
    ap.add_argument('--list', action='store_true', help='print every function, not only the differences')
    args = ap.parse_args()

    insns, image = disassemble(args.ours), image_range(args.ours)
    base, text = section(args.theirs, '.text')
    wanted = functions(args.ours, args.match)
    found, calls, names, sizes = {}, {}, {}, {}
    for addr, size, name in wanted:
        names[addr], sizes[addr] = name, size
        m = masked(insns, addr, size, image)
        if m is None:
            continue
        calls[addr] = m[2]
        hits = find(text, m[0], m[1])
        if hits:
            found[addr] = [base + h for h in hits]

    # A call masked above must still reach the same function in both.
    wrong = {}
    changed = True
    while changed:
        changed = False
        for addr, places in list(found.items()):
            good = []
            for place in places:
                for offset, target in calls[addr]:
                    if target not in found:
                        continue
                    at = place - base + offset
                    goes = place + offset + 5 + int.from_bytes(text[at + 1:at + 5], 'little', signed=True)
                    if goes not in found[target]:
                        wrong[addr] = names[target]
                        break
                else:
                    good.append(place)
            if len(good) != len(places):
                changed = True
                if good:
                    found[addr] = good
                    wrong.pop(addr, None)
                else:
                    del found[addr]

    missing = [a for a, _, _ in wanted if a not in found]
    for addr, size, name in wanted:
        if addr in found:
            if args.list:
                print('same     %4d bytes at %s  %s' % (size, ','.join('%x' % p for p in found[addr][:3]), name))
        elif addr in wrong:
            print('DIFFERS  %4d bytes (calls another %s)  %s' % (size, wrong[addr], name))
        else:
            print('NOTFOUND %4d bytes  %s' % (size, name))
    print('%d of %d functions found (%d of %d bytes)' % (
        len(found), len(wanted), sum(sizes[a] for a in found), sum(sizes.values())))
    return 1 if missing else 0


if __name__ == '__main__':
    sys.exit(main())
