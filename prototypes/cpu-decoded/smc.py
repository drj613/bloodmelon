#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Small self-modifying programs, run by the reference and the decoded interpreter.

    ./smc.py REF DEC [--random N] [--keep DIR] [--only NAME] [--stats]

REF and DEC are built from `make.py --ref` and `make.py`. Each program runs in slices of
changing length (smc.blood); after every slice both CPUs print their registers, CPSR,
timestamp, fetched words and trace hash, and the two outputs must be the same byte for
byte. Exit status 1 if any differs.
"""
import argparse
import os
import random
import struct
import subprocess
import sys
import tempfile

MAIN = 0x02000000
NOP_ARM = 0xE1A00000
NOP_T = 0x46C0
AL = 0xE

# A generic machine setup: ITCM mirrored through the first 32 MiB, DTCM at 0x027E0000,
# protection unit on with every region readable, writable and executable.
CP15 = [0x0005707D, 0x027E000A, 0x20, 0x14, 0x14, 0x14, 0x33333333, 0x33333333,
        0x3F, 0x04000033, 0x0200002B, 0x027E001B, 0xFFFF001D, 0x31, 0x0300002F, 0,
        0x02000000, 0x027E0000, 0xFFFFC000, 0xFFFF0000, 0]
MEM_ITCM, MEM_MAIN, MEM_SWRAM, MEM_WRAM7, MEM_BIOS9, MEM_BIOS7 = 3, 0, 1, 2, 5, 6


# ---- ARM encodings -----------------------------------------------------------

def dp_imm(op, rd, rn, imm, s=0, cond=AL):
    assert 0 <= imm < 256
    return cond << 28 | 1 << 25 | op << 21 | s << 20 | rn << 16 | rd << 12 | imm


def dp_reg(op, rd, rn, rm, shift=0, kind=0, s=0, cond=AL):
    return cond << 28 | op << 21 | s << 20 | rn << 16 | rd << 12 | shift << 7 | kind << 5 | rm


AND, EOR, SUB, RSB, ADD, ADC, SBC, CMP, ORR, MOV, BIC, MVN = 0, 1, 2, 3, 4, 5, 6, 10, 12, 13, 14, 15


def mem(load, rd, rn, off=0, byte=0, pre=1, wb=0, cond=AL):
    u = 1 if off >= 0 else 0
    return (cond << 28 | 1 << 26 | pre << 24 | u << 23 | byte << 22 | wb << 21 | load << 20
            | rn << 16 | rd << 12 | abs(off))


def mem_h(load, rd, rn, off=0, sh=1, cond=AL):
    u = 1 if off >= 0 else 0
    a = abs(off)
    return (cond << 28 | 1 << 24 | u << 23 | 1 << 22 | load << 20 | rn << 16 | rd << 12
            | (a >> 4) << 8 | 1 << 7 | sh << 5 | 1 << 4 | a & 15)


def block(load, rn, regs, pre, up, wb=1, cond=AL):
    return cond << 28 | 4 << 25 | pre << 24 | up << 23 | wb << 21 | load << 20 | rn << 16 | regs


def branch(at, to, cond=AL, link=0):
    return cond << 28 | 0xA << 24 | link << 24 | ((to - at - 8) >> 2) & 0xFFFFFF


def bx(rm, cond=AL):
    return cond << 28 | 0x012FFF10 | rm


SWI, UND = 0xEF000000, 0xE7F000F0
SUBS_PC_LR_4, MOVS_PC_LR = 0xE25EF004, 0xE1B0F00E


# ---- Thumb encodings ---------------------------------------------------------

def t_imm(op, rd, imm):
    """op: 0 mov, 1 cmp, 2 add, 3 sub."""
    return 0x2000 | op << 11 | rd << 8 | imm


def t_alu(op, rd, rm):
    return 0x4000 | op << 6 | rm << 3 | rd


def t_shift(op, rd, rm, n):
    return op << 11 | n << 6 | rm << 3 | rd


def t_mem(kind, rd, rn, off):
    """kind: 'str', 'ldr', 'strb', 'ldrb', 'strh', 'ldrh'; off in bytes."""
    op, scale = {'str': (0x6000, 4), 'ldr': (0x6800, 4), 'strb': (0x7000, 1), 'ldrb': (0x7800, 1),
                 'strh': (0x8000, 2), 'ldrh': (0x8800, 2)}[kind]
    assert off % scale == 0 and 0 <= off // scale < 32
    return op | (off // scale) << 6 | rn << 3 | rd


def t_sp(load, rd, off):
    return (0x9800 if load else 0x9000) | rd << 8 | off // 4


def t_cond(at, to, cond):
    off = (to - at - 4) >> 1
    assert -128 <= off < 128
    return 0xD000 | cond << 8 | off & 0xFF


def t_b(at, to):
    return 0xE000 | ((to - at - 4) >> 1) & 0x7FF


def t_bx(rm):
    return 0x4700 | rm << 3


T_SWI = 0xDF00


# ---- a program ---------------------------------------------------------------

class Code:
    """Instructions laid down from `base`, ARM words or Thumb halfwords."""

    def __init__(self, base, thumb=False):
        self.base, self.thumb, self.items = base, thumb, []

    @property
    def here(self):
        return self.base + len(self.items) * (2 if self.thumb else 4)

    def emit(self, *words):
        at = self.here
        self.items.extend(words)
        return at

    def put(self, at, word):
        self.items[(at - self.base) // (2 if self.thumb else 4)] = word

    def words(self):
        """Address to 32-bit word, for the pokes."""
        out = {}
        size = 2 if self.thumb else 4
        for i, w in enumerate(self.items):
            a = self.base + i * size
            k = a & ~3
            if size == 4:
                out[k] = w
            else:
                sh = (a & 2) * 8
                out[k] = out.get(k, 0) & ~(0xFFFF << sh) | (w & 0xFFFF) << sh
        return out


def where(addr):
    """The memory and offset the pokes of an address go to."""
    top = addr >> 24
    if addr < 0x02000000:
        return MEM_ITCM << 24 | addr & 0x7FFF
    if top == 2:
        return MEM_MAIN << 24 | addr & 0x3FFFFF
    if addr >= 0xFFFF0000:
        return MEM_BIOS9 << 24 | addr & 0xFFF
    if addr >= 0x03800000:
        return MEM_WRAM7 << 24 | addr & 0xFFFF
    return MEM_SWRAM << 24 | addr & 0x7FFF


class Program:
    def __init__(self, name, slices=600):
        self.name, self.slices = name, slices
        self.pokes = {}
        self.regs = {9: [0] * 16, 7: [0] * 16}
        self.cpsr = {9: 0x1F, 7: 0x1F}
        self.entry = {}
        self.events = {}

    def load(self, code):
        for a, w in code.words().items():
            self.pokes[where(a)] = w

    def poke(self, addr, *words):
        for i, w in enumerate(words):
            self.pokes[where(addr + 4 * i)] = w & 0xFFFFFFFF

    def idle(self, cpu):
        at = 0x02300000 if cpu == 9 else 0x02300100
        self.poke(at, branch(at, at))
        self.entry[cpu] = at

    def ramw(self, s, cpu, addr, val, bits=32):
        """A device write before slice `s`."""
        rec = struct.pack('<BBBBIQQ', 6, 0 if cpu == 9 else 1, bits, 0, addr, 0, val)
        self.events.setdefault(s, []).append(rec)

    def change(self, s, cpu, field, val):
        """A K_SET change before slice `s` (fields: bus.blood apply_set)."""
        rec = struct.pack('<BBBBIQQ', 5, 0 if cpu == 9 else 1, field, 0, 0, 0, val)
        self.events.setdefault(s, []).append(rec)

    def pack(self):
        for cpu in (9, 7):
            if cpu not in self.entry:
                self.idle(cpu)
        # exception handlers in the two BIOSes: undefined, SWI, IRQ
        for off, words in ((4, [MOVS_PC_LR, MOVS_PC_LR]), (0x18, [dp_imm(ADD, 6, 6, 1), SUBS_PC_LR_4])):
            for i, w in enumerate(words):
                self.pokes.setdefault(MEM_BIOS9 << 24 | off + 4 * i, w)
                self.pokes.setdefault(MEM_BIOS7 << 24 | off + 4 * i, w)
        states = b''
        for cpu in (9, 7):
            r = list(self.regs[cpu])
            r[15] = self.entry[cpu]
            st = struct.pack('<16I', *[x & 0xFFFFFFFF for x in r]) + struct.pack('<I', self.cpsr[cpu])
            st += bytes(32)
            # banked stacks in main RAM
            for k in range(4):
                st += struct.pack('<3I', 0x02380000 + 0x1000 * k + (0 if cpu == 9 else 0x10000), 0, 0x10)
            st += bytes(180 - len(st))
            states += st
        blob = b''
        table = []
        for s in range(self.slices):
            if s in self.events:
                table.append(len(blob))
                blob += b''.join(self.events[s]) + struct.pack('<BBBBIQQ', 0xFF, 0, 0, 0, 0, 0, 0)
            else:
                table.append(0xFFFFFFFF)
        cp15 = struct.pack('<21I', *CP15)
        profile = (b'smc'.ljust(16, b'\0') + cp15).ljust(100, b'\0')
        profile = profile + struct.pack('<II', 3, 0x1204)
        profile = profile.ljust(128, b'\0')
        pokes = b''.join(struct.pack('<II', k, v) for k, v in sorted(self.pokes.items()))
        head = struct.pack('<4sIII', b'SMC1', self.slices, len(blob), len(self.pokes))
        return head + profile + states + struct.pack('<%dI' % self.slices, *table) + pokes + blob


# ---- store ahead of the program counter --------------------------------------

def store_ahead(name, cpu, base, thumb, ahead, width, align=0, target_base=None):
    """A loop that rewrites the instruction `ahead` instructions after its own store, and
    runs it. r3 adds up what ran."""
    p = Program(name)
    c = Code(base + align, thumb)
    if not thumb:
        one, two = dp_imm(ADD, 3, 3, 1), dp_imm(ADD, 3, 3, 0x40)
        loop = c.here
        c.emit(dp_reg(EOR, 0, 0, 4), mem(0, 0, 2) if width == 32 else mem_h(0, 0, 2))
        for _ in range(ahead - 1):
            c.emit(NOP_ARM)
        target = c.emit(one)
        c.emit(dp_imm(ADD, 7, 7, 1), dp_imm(ADD, 3, 3, 0), dp_imm(SUB, 5, 5, 1, s=1))
        c.emit(branch(c.here, loop, cond=1))
        c.emit(dp_imm(MOV, 5, 0, 50))
        c.emit(branch(c.here, loop))
        p.regs[cpu][0], p.regs[cpu][4] = one, one ^ two
    else:
        one, two = t_imm(2, 3, 1), t_imm(2, 3, 0x40)
        loop = c.here
        c.emit(t_alu(1, 0, 4), t_mem('strh' if width == 16 else 'str', 0, 2, 0))
        for _ in range(ahead - 1):
            c.emit(NOP_T)
        if width == 32 and c.here & 2:
            c.emit(NOP_T)
        target = c.emit(one)
        c.emit(t_imm(2, 7, 1) if width == 16 else t_imm(2, 3, 2), NOP_T, t_imm(3, 5, 1))
        c.emit(t_cond(c.here, loop, 1))
        c.emit(t_imm(0, 5, 50))
        c.emit(t_b(c.here, loop))
        if width == 16:
            p.regs[cpu][0], p.regs[cpu][4] = one, one ^ two
        else:
            pair_a = one | c.items[(target - c.base) // 2 + 1] << 16
            pair_b = two | t_imm(2, 7, 1) << 16
            p.regs[cpu][0], p.regs[cpu][4] = pair_a, pair_a ^ pair_b
    p.regs[cpu][2] = target
    p.regs[cpu][5] = 50
    p.load(c)
    p.entry[cpu] = c.base | (1 if thumb else 0)
    return p


def store_programs():
    out = []
    spots = [(9, MAIN + 0x1000, 'main'), (9, 0x01000200, 'itcm'), (7, MAIN + 0x2000, 'main'),
             (7, 0x03800400, 'wram7')]
    for cpu, base, where_ in spots:
        for ahead in (1, 2, 3, 4):
            out.append(store_ahead(f'arm{cpu}-{where_}-ahead{ahead}', cpu, base, False, ahead, 32))
        for ahead in (1, 2, 3, 4, 5):
            for align in (0, 2):
                out.append(store_ahead(f'thumb{cpu}-{where_}-h-ahead{ahead}-a{align}', cpu, base, True,
                                       ahead, 16, align))
            out.append(store_ahead(f'thumb{cpu}-{where_}-w-ahead{ahead}', cpu, base, True, ahead, 32))
    # the store on one 1 KiB page, the target on the next, and straddling it either way
    for cpu in (9, 7):
        for back in (4, 8, 12, 16, 20):
            out.append(store_ahead(f'arm{cpu}-page-back{back}', cpu, MAIN + 0x4400 - back, False, 2, 32))
            out.append(store_ahead(f'thumb{cpu}-page-back{back}', cpu, MAIN + 0x5400 - back, True, 2, 16))
    return out


def cross_cpu(name, writer, runner, thumb, base):
    """One CPU rewrites the instructions the other is running."""
    p = Program(name, slices=1500)
    c = Code(base, thumb)
    if thumb:
        loop = c.here
        one, two = t_imm(2, 3, 1), t_imm(2, 3, 0x40)
        for _ in range(3):
            c.emit(NOP_T)
        target = c.emit(one)
        c.emit(NOP_T, t_imm(2, 7, 1))
        c.emit(t_b(c.here, loop))
    else:
        loop = c.here
        one, two = dp_imm(ADD, 3, 3, 1), dp_imm(ADD, 3, 3, 0x40)
        c.emit(NOP_ARM, NOP_ARM)
        target = c.emit(one)
        c.emit(dp_imm(ADD, 7, 7, 1))
        c.emit(branch(c.here, loop))
    p.load(c)
    p.entry[runner] = base | (1 if thumb else 0)
    w = Code(MAIN + 0x8000)
    top = w.here
    w.emit(dp_reg(EOR, 0, 0, 4), mem_h(0, 0, 2) if thumb else mem(0, 0, 2))
    for _ in range(7):
        w.emit(dp_imm(ADD, 1, 1, 1))
    w.emit(branch(w.here, top))
    p.load(w)
    p.entry[writer] = w.base
    p.regs[writer][0], p.regs[writer][4], p.regs[writer][2] = one, one ^ two, target
    return p


def cross_programs():
    out = []
    for writer, runner in ((7, 9), (9, 7)):
        out.append(cross_cpu(f'cross-arm{runner}-written-by-{writer}', writer, runner, False, MAIN + 0x6000))
        out.append(cross_cpu(f'cross-thumb{runner}-written-by-{writer}', writer, runner, True, MAIN + 0x7000))
    return out


def dma(name, cpu, base, thumb, every):
    """A device rewrites the loop, sometimes the words already fetched."""
    p = Program(name, slices=900)
    c = Code(base, thumb)
    if thumb:
        loop = c.here
        for i in range(12):
            c.emit(t_imm(2, 3, i))
        c.emit(t_b(c.here, loop))
    else:
        loop = c.here
        for i in range(8):
            c.emit(dp_imm(ADD, 3, 3, i))
        c.emit(branch(c.here, loop))
    p.load(c)
    p.entry[cpu] = base | (1 if thumb else 0)
    rng = random.Random(name)
    n = len(c.items) - 1
    for s in range(1, p.slices, every):
        i = rng.randrange(n)
        if thumb:
            p.ramw(s, cpu, base + 2 * i, t_imm(2, 3, rng.randrange(256)), 16)
        else:
            p.ramw(s, cpu, base + 4 * i, dp_imm(ADD, 3, 3, rng.randrange(256)))
    return p


def remap(name, cpu, base, maps):
    """Shared WRAM is mapped elsewhere under the running code."""
    p = Program(name, slices=900)
    for half, add in ((0, 1), (0x4000, 0x40)):
        c = Code(base + half)
        loop = c.here
        for i in range(6):
            c.emit(dp_imm(ADD, 3, 3, add))
        c.emit(mem(0, 3, 2), dp_imm(ADD, 7, 7, 1), branch(c.here, loop))
        for a, w in c.words().items():
            p.pokes[MEM_SWRAM << 24 | a & 0x7FFF] = w
    p.regs[cpu][2] = MAIN + 0x9000
    p.entry[cpu] = base
    p.change(0, cpu, 5, maps[0])
    for i, s in enumerate(range(5, p.slices, 7)):
        p.change(s, cpu, 5, maps[(i + 1) % len(maps)])
    return p


def exceptions(name, cpu, thumb):
    """Interrupts, halts, SWI and undefined instructions inside straight runs."""
    p = Program(name, slices=900)
    base = MAIN + 0xA000
    c = Code(base, thumb)
    if thumb:
        loop = c.here
        for i in range(5):
            c.emit(t_imm(2, 3, 1))
        c.emit(T_SWI)
        for i in range(4):
            c.emit(t_imm(2, 7, 1))
        c.emit(t_b(c.here, loop))
    else:
        loop = c.here
        for i in range(5):
            c.emit(dp_imm(ADD, 3, 3, 1))
        c.emit(SWI, dp_imm(ADD, 7, 7, 1), UND, dp_imm(ADD, 7, 7, 2))
        c.emit(branch(c.here, loop))
    p.load(c)
    p.entry[cpu] = base | (1 if thumb else 0)
    for s in range(3, p.slices, 17):
        p.change(s, cpu, 1, 1)
        p.change(s + 2, cpu, 1, 0)
    for s in range(11, p.slices, 97):
        p.change(s, cpu, 2, 1)
        p.change(s + 3, cpu, 2, 0)
    return p


def middle(name, cpu, thumb):
    """Jumps into the middle of runs, through registers and by writing the PC."""
    p = Program(name, slices=600)
    base = MAIN + 0xB000
    c = Code(base, thumb)
    if thumb:
        top = c.here
        for i in range(8):
            c.emit(t_imm(2, 3, 1))
        c.emit(t_imm(2, 1, 2))                 # r1: next landing, in bytes
        c.emit(t_imm(0, 0, 14), t_alu(0, 1, 0))  # r1 &= 14
        c.emit(t_alu(12, 0, 0))                # keep flags moving
        c.emit(0x4600 | 2 << 3 | 0, 0x1840)    # mov r0, r2; adds r0, r0, r1
        c.emit(t_bx(0))
        p.regs[cpu][2] = base | 1
    else:
        top = c.here
        for i in range(8):
            c.emit(dp_imm(ADD, 3, 3, 1))
        c.emit(dp_imm(ADD, 1, 1, 4), dp_imm(AND, 1, 1, 0x1C))
        # add pc, r2, r1: into the middle of the run above
        c.emit(dp_reg(ADD, 15, 2, 1))
        p.regs[cpu][2] = top
    p.load(c)
    p.entry[cpu] = base | (1 if thumb else 0)
    return p


def pc_writeback(name, cpu):
    """A store whose base is R15 written back: R15 moves without a jump."""
    p = Program(name, slices=300)
    base = MAIN + 0xC000
    c = Code(base)
    top = c.here
    c.emit(dp_imm(ADD, 3, 3, 1))
    c.emit(mem(0, 0, 15, 4, pre=0))          # str r0, [pc], #4
    for i in range(6):
        c.emit(dp_imm(ADD, 3, 3, 2))
    c.emit(branch(c.here, top))
    p.regs[cpu][0] = dp_imm(ADD, 7, 7, 1)
    p.load(c)
    p.entry[cpu] = base
    return p


def rand_program(seed, cpu, thumb):
    """A random loop of ALU, loads, stores (some into its own code), branches and calls."""
    rng = random.Random(seed)
    p = Program(f'random-{"thumb" if thumb else "arm"}{cpu}-{seed}', slices=700)
    base = MAIN + 0x10000 + (rng.randrange(64) * 16)
    data = MAIN + 0x20000
    n = rng.randrange(20, 90)
    c = Code(base, thumb)
    size = 2 if thumb else 4
    # r8 (ARM) or r6 (Thumb): code base, r9 or r7: data base
    fixups = []
    for i in range(n):
        k = rng.randrange(100)
        # r5 (Thumb) and r10-r12 (ARM) keep the words the stores write into the code
        hi = 5 if thumb else 6
        rd, rn, rm = rng.randrange(hi), rng.randrange(hi), rng.randrange(hi)
        if thumb:
            if k < 30:
                c.emit(t_imm(rng.choice((0, 2, 3, 1)), rd, rng.randrange(256)))
            elif k < 45:
                c.emit(t_alu(rng.choice((0, 1, 2, 3, 5, 6, 10, 12, 13, 14, 15)), rd, rm))
            elif k < 52:
                c.emit(t_shift(rng.randrange(3), rd, rm, rng.randrange(32)))
            elif k < 62:
                c.emit(t_mem(rng.choice(('ldr', 'str', 'ldrh', 'strh', 'ldrb', 'strb')), rd, 7,
                             rng.randrange(8) * 4))
            elif k < 66:
                c.emit(t_sp(rng.randrange(2), rd, rng.randrange(16) * 4))
            elif k < 76:
                # write an instruction into the loop
                c.emit(t_mem('strh', 5, 6, rng.randrange(min(n, 31)) * 2))
            elif k < 86:
                fixups.append((c.emit(0), rng.randrange(14)))
            else:
                c.emit(t_imm(2, rd, rng.randrange(4)))
        else:
            cond = AL if rng.random() < 0.75 else rng.randrange(14)
            s = rng.randrange(2)
            if k < 25:
                op = rng.choice((AND, EOR, SUB, ADD, ADC, SBC, ORR, MOV, BIC, MVN))
                c.emit(dp_imm(op, rd, 0 if op in (MOV, MVN) else rn, rng.randrange(256), s=s, cond=cond))
            elif k < 45:
                op = rng.choice((AND, EOR, SUB, ADD, RSB, ADC, ORR, MOV, BIC))
                c.emit(dp_reg(op, rd, 0 if op == MOV else rn, rm, rng.randrange(32), rng.randrange(4), s=s,
                              cond=cond))
            elif k < 50:
                c.emit(dp_reg(CMP, 0, rn, rm, s=1, cond=cond))
            elif k < 62:
                load = rng.randrange(2)
                c.emit(mem(load, rd, 9, rng.randrange(-64, 64), byte=rng.randrange(2), cond=cond))
            elif k < 66:
                c.emit(mem_h(rng.randrange(2), rd, 9, rng.randrange(32) * 2, cond=cond))
            elif k < 70:
                regs = rng.randrange(1, 64)
                c.emit(block(0, 13, regs, 1, 0, cond=cond), block(1, 13, regs, 0, 1, cond=cond))
            elif k < 80:
                c.emit(mem(0, rng.randrange(10, 13), 8, rng.randrange(n) * 4, cond=cond))
            elif k < 90:
                fixups.append((c.emit(0), cond))
            else:
                c.emit(dp_imm(ADD, rd, rd, rng.randrange(4), cond=cond))
    end = c.here
    for at, cond in fixups:
        to = at + size * rng.randrange(1, 6)
        to = min(to, end)
        c.put(at, t_cond(at, to, cond) if thumb else branch(at, to, cond=cond))
    if thumb:
        c.emit(t_b(c.here, base))
    else:
        c.emit(branch(c.here, base))
    p.load(c)
    for i in range(6):
        p.regs[cpu][i] = rng.getrandbits(32)
    # what the self-modifying stores write: harmless instructions
    if thumb:
        p.regs[cpu][5] = t_imm(2, rng.randrange(5), rng.randrange(256))
    else:
        for r in (10, 11, 12):
            p.regs[cpu][r] = dp_imm(ADD, rng.randrange(6), rng.randrange(6), rng.randrange(256))
    if thumb:
        p.regs[cpu][6], p.regs[cpu][7] = base, data
    else:
        p.regs[cpu][8], p.regs[cpu][9] = base, data
    p.regs[cpu][13] = MAIN + 0x30000
    p.entry[cpu] = base | (1 if thumb else 0)
    for s in range(rng.randrange(1, 40), p.slices, rng.randrange(20, 80)):
        p.change(s, cpu, 1, 1)
        p.change(s + 1, cpu, 1, 0)
    return p


def programs(nrandom):
    out = store_programs() + cross_programs()
    for cpu in (9, 7):
        for thumb in (False, True):
            t = 'thumb' if thumb else 'arm'
            out.append(dma(f'dma-{t}{cpu}-main', cpu, MAIN + 0xD000, thumb, 1))
            out.append(dma(f'dma-{t}{cpu}-rarely', cpu, MAIN + 0xE000, thumb, 13))
            out.append(exceptions(f'exceptions-{t}{cpu}', cpu, thumb))
            out.append(middle(f'middle-{t}{cpu}', cpu, thumb))
        out.append(pc_writeback(f'pc-writeback-{cpu}', cpu))
    out.append(remap('remap-arm9', 9, 0x03000000, (0, 1, 2, 0, 2, 1)))
    out.append(remap('remap-arm7', 7, 0x03000000, (3, 2, 1, 3, 1, 2)))
    for seed in range(nrandom):
        cpu = 9 if seed % 2 == 0 else 7
        out.append(rand_program(seed, cpu, seed % 4 >= 2))
    return out


def main():
    a = argparse.ArgumentParser()
    a.add_argument('ref')
    a.add_argument('dec')
    a.add_argument('--random', type=int, default=200)
    a.add_argument('--keep')
    a.add_argument('--only')
    a.add_argument('--stats', action='store_true')
    args = a.parse_args()
    d = args.keep or tempfile.mkdtemp(prefix='smc-', dir=os.environ.get('TMPDIR'))
    os.makedirs(d, exist_ok=True)
    bad, total = [], 0
    stats = {}
    for p in programs(args.random):
        if args.only and args.only not in p.name:
            continue
        total += 1
        path = os.path.join(d, p.name + '.smc')
        with open(path, 'wb') as f:
            f.write(p.pack())
        outs = []
        for b in (args.ref, args.dec):
            r = subprocess.run([os.path.abspath(b), 'smc', path], capture_output=True)
            outs.append((r.returncode, r.stdout))
        stats[p.name] = dict(kv.split('=') for kv in r.stderr.decode().split() if '=' in kv)
        if outs[0] != outs[1] or outs[0][0] != 0:
            x, y = outs[0][1].split(b'\n'), outs[1][1].split(b'\n')
            line = next((i for i, (s, t) in enumerate(zip(x, y)) if s != t), min(len(x), len(y)))
            bad.append(p.name)
            print(f'DIFF {p.name}: exit {outs[0][0]} {outs[1][0]}, first at line {line}')
            continue
        if not args.keep:
            os.remove(path)
    if not args.keep and not bad:
        os.rmdir(d)
    sums = {k: sum(int(s.get(k, 0)) for s in stats.values()) for k in ('run', 'stepped', 'invalidated', 'runs')}
    print('decoded build: ' + ' '.join(f'{k}={v}' for k, v in sums.items()))
    if args.stats:
        for name, s in stats.items():
            print(name, s)
    print(f'smc: {total - len(bad)} of {total} programs identical')
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
