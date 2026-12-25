# SPDX-License-Identifier: GPL-3.0-or-later
"""Random programs for remap.py: program(seed) returns the assembly of one.

Both CPUs call small routines, write over them and move the memory map at random, and
report every value. The programs expect nothing: the replay compares them with the
reference. What keeps them running is that every address either CPU calls holds
`mov r0, #k; bx lr` under every mapping it is called with, whoever wrote there last.
"""
import random

OPERATIONS = {"ARM9": 300, "ARM7": 300}

ROUTINE9, ROUTINE7, THUMB = 0x02140000, 0x02140800, 0x02150000
ITCM_ROUTINE = 0x00001100
SHARED = (0x03000100, 0x03004100)
OWN7 = (0x03800100, 0x03804100)
WIFI_ROUTINE = 0x04804100

# Where data goes: never an address that is called.
DATA = (0x02100000, 0x02101000, 0x02102000, 0x02104000, 0x027E0040, 0x00002000,
        0x0000A000, 0x01002000, 0x03000200, 0x03004200)
DATA7 = (0x02100000, 0x02101000, 0x03000200, 0x03004200, 0x03800200, 0x03804200)

# ITCM size field and the bytes it covers. Larger sizes would cover the program.
ITCM_SIZES = {0x0C: 0x8000, 0x0E: 0x10000, 0x18: 0x200000, 0x20: 0x2000000}
# No base covers the program, its stacks or the flags.
DTCM_BASES = (0x027E0000, 0x02100000, 0x02140000, 0x03000000, 0x0E000000)
# (base, size field): 4 KB is 11, 8 KB 12, 16 KB 13, 32 KB 14, 64 KB 15.
REGIONS = ((0x02100000, 11), (0x02100000, 12), (0x02100000, 15), (0x02101000, 11),
           (0x02140000, 11), (0x02140000, 15), (0x027E0000, 13), (0x03000000, 11),
           (0x03000000, 14), (0x00001000, 11), (0x00008000, 14))
PERMISSIONS = (0, 1, 2, 3, 3, 3, 5, 6)

USER, SYSTEM, SUPERVISOR, IRQ = 0x10, 0x1F, 0xD3, 0xD2


class Program:
    def __init__(self, rng, cpu):
        self.rng = rng
        self.cpu = cpu
        self.lines = []
        self.words = []             # DMA sources
        self.labels = 0
        self.mode = SYSTEM
        self.wramcnt = 0
        self.itcm = 0x20
        self.wifi = True

    def emit(self, *lines):
        self.lines += ("    " + line for line in lines)

    def label(self):
        self.labels += 1
        return "at%d" % self.labels

    def table(self, *words):
        name = self.label()
        self.words.append("%s: .word %s" % (name, ", ".join("0x%08X" % w for w in words)))
        return name

    # both CPUs

    def callable_addresses(self):
        if self.cpu == "ARM7":
            out = [ROUTINE7, ROUTINE9, THUMB + 1, *SHARED, *OWN7]
            return out + [WIFI_ROUTINE] if self.wifi else out
        out = [ROUTINE9, ROUTINE7, THUMB + 1, ITCM_ROUTINE]
        if ITCM_SIZES[self.itcm] > 0x8000:
            out.append(ITCM_ROUTINE + 0x8000)
        if ITCM_SIZES[self.itcm] > 0x1000000:
            out.append(ITCM_ROUTINE + 0x1000000)
        if self.wramcnt != 3:       # 3 leaves the ARM9 no shared WRAM
            out += SHARED
        return out

    def call(self):
        self.emit("ldr r1, =0x%08X" % self.rng.choice(self.callable_addresses()),
                  "mov r0, #0", "call r1", "tell r0")

    def write_routine(self):
        """A new immediate for some routine, by one of the ways to write it."""
        rng = self.rng
        at = rng.choice(self.callable_addresses()) & ~1
        k = rng.randrange(1, 256)
        if at == THUMB:
            words = [0x47702000 + k]
            forms = ["str", "strh", "strb", "stm", "dma"]
        else:
            words = [0xE3A00000 + k, 0xE12FFF1E]
            forms = ["str", "strh", "strb", "stm", "dma", "dma"]
        form = rng.choice(forms)
        if at == WIFI_ROUTINE and form == "strb":
            form = "strh"           # Wi-Fi RAM takes no byte writes
        self.emit("ldr r2, =0x%08X" % at)
        if form == "str":
            self.emit("ldr r0, =0x%08X" % words[0], "str r0, [r2]")
        elif form == "strh":
            self.emit("ldr r0, =0x%04X" % (words[0] & 0xFFFF), "strh r0, [r2]")
        elif form == "strb":
            self.emit("mov r0, #%d" % k, "strb r0, [r2]")
        elif form == "stm":
            regs = ["r0", "r1"][:len(words)]
            self.emit(*("ldr %s, =0x%08X" % p for p in zip(regs, words)),
                      "stmia r2, {%s}" % ", ".join(regs))
        else:
            self.dma("r2", self.table(*words), len(words))

    def dma(self, dest, source, count):
        self.emit("ldr r3, =0x040000D4", "ldr r0, =%s" % source, "str r0, [r3]",
                  "str %s, [r3, #4]" % dest, "ldr r0, =0x%08X" % (0x84000000 + count),
                  "str r0, [r3, #8]", "nop", "nop")

    def ahead(self):
        """Writes over the instruction two ahead, which is already fetched, or three."""
        at, gap = self.label(), self.rng.choice((1, 2))
        self.emit("ldr r4, =0x%08X" % (0xE3A00000 + self.rng.randrange(1, 256)),
                  "adr r2, %s" % at, "str r4, [r2]", *["nop"] * gap)
        self.lines.append("%s:" % at)
        self.emit("mov r0, #0", "tell r0")

    def store(self):
        rng = self.rng
        at = rng.choice(DATA if self.cpu == "ARM9" else DATA7)
        self.emit("ldr r2, =0x%08X" % at, "ldr r1, =0x%08X" % (0x50000000 + rng.randrange(1 << 24)))
        form = rng.choice(("str r1, [r2]", "strh r1, [r2, #2]", "strb r1, [r2, #1]",
                           "stmia r2, {r0, r1}"))
        self.emit(form)

    def load(self):
        rng = self.rng
        at = rng.choice((DATA if self.cpu == "ARM9" else DATA7) + tuple(
            a & ~1 for a in self.callable_addresses()))
        narrow = rng.choice(("ldr r1, [r2]", "ldrh r1, [r2, #2]", "ldrb r1, [r2, #1]"))
        self.emit("ldr r2, =0x%08X" % at)
        if self.cpu == "ARM7":
            self.emit(narrow, "tell r1")
            return
        # An aborted LDR leaves an unspecified value on the reference (abort_load.S), so
        # an LDM asks first: it leaves r1 alone when the protection unit refuses.
        self.emit("ldr r1, =0xBAD", "ldmia r2, {r1}", "tell r1", "ldr r12, =0xBAD", "cmp r1, r12",
                  narrow.replace(" ", "ne ", 1), "tell r1")

    def gba_read(self):
        self.emit("ldr r2, =0x08000000")
        if self.cpu == "ARM9":
            self.emit("ldr r1, =0xBAD", "ldmia r2, {r1}")
        else:
            self.emit(self.rng.choice(("ldr r1, [r2]", "ldrh r1, [r2]", "ldmia r2, {r0, r1}")))
        self.emit("tell r1")

    def banked(self):
        self.emit("tell sp", "tell lr")

    def delay(self):
        at = self.label()
        self.emit("mov r0, #%d" % self.rng.randrange(1, 60))
        self.lines.append("%s:" % at)
        self.emit("subs r0, r0, #1", "bne %s" % at)

    # ARM9

    def cp15(self, name, value):
        self.emit("ldr r0, =0x%08X" % value, "%s(r0)" % name)

    def dtcm(self):
        self.cp15("DTCM", self.rng.choice(DTCM_BASES) | self.rng.choice((3, 4, 5, 5, 6, 7)) << 1)

    def itcm_size(self):
        self.itcm = self.rng.choice(list(ITCM_SIZES))
        self.cp15("ITCM", self.itcm)

    def control(self):
        value = 0x00040078          # ITCM stays on: the vectors are in it
        for bit, odds in ((0x1, 0.7), (0x4, 0.5), (0x1000, 0.5), (0x10000, 0.8)):
            value |= bit if self.rng.random() < odds else 0
        self.cp15("CONTROL", value)

    def region(self):
        n = self.rng.randrange(1, 8)
        base, size = self.rng.choice(REGIONS)
        enabled = 1 if self.rng.random() < 0.85 else 0
        self.emit("ldr r0, =0x%08X" % (base | size << 1 | enabled), "REGION(%d, r0)" % n)

    def permissions(self):
        value = 3
        for n in range(1, 8):
            value |= self.rng.choice(PERMISSIONS) << 4 * n
        self.cp15(self.rng.choice(("DATA_PERM", "CODE_PERM")), value)

    def cache_bits(self):
        self.cp15(self.rng.choice(("DATA_CACHE", "CODE_CACHE", "WRITE_BUF")), self.rng.randrange(256))

    def wram(self):
        self.wramcnt = self.rng.randrange(4)
        self.emit("ldr r2, =0x04000247", "mov r0, #%d" % self.wramcnt, "strb r0, [r2]")

    def slot_waits(self):
        value = self.rng.randrange(32) | (0x80 if self.rng.random() < 0.2 else 0)
        self.emit("ldr r2, =0x04000204", "ldr r0, =0x%04X" % value, "strh r0, [r2]")

    def leave_user(self):
        self.emit("swi 0")
        self.mode = SYSTEM

    def change_mode(self):
        mode = self.rng.choice((USER, USER, USER, SYSTEM, SUPERVISOR, IRQ))
        how = self.rng.choice(("msr", "movs", "ldm"))
        if how == "msr":
            self.emit("msr cpsr_c, #0x%02X" % mode)
        else:
            # an exception return, from supervisor mode
            at = self.label()
            self.emit("msr cpsr_c, #0xD3", "mov r0, #0x%02X" % mode, "msr spsr_cxsf, r0",
                      "adr lr, %s" % at)
            if how == "movs":
                self.emit("movs pc, lr")
            else:
                self.emit("push {lr}", "ldmfd sp!, {pc}^")
            self.lines.append("%s:" % at)
        self.mode = mode
        self.banked()

    def user_registers(self):
        """A block transfer of the user bank, which changes no permission."""
        # No region or TCM ever covers this address: an abort would swap the register banks.
        self.emit("ldr r2, =0x02200000", "ldmia r2, {r13}^", "nop", "stmia r2, {r13}^", "nop")
        self.load()

    # ARM7

    def own_mode(self):
        self.emit("msr cpsr_c, #0x%02X" % self.rng.choice((SYSTEM, SUPERVISOR, IRQ)))
        self.banked()

    def wifi_power(self):
        self.wifi = self.rng.random() < 0.6
        self.emit("ldr r2, =0x04000304", "mov r0, #%d" % (3 if self.wifi else 1), "strh r0, [r2]")

    def wifi_waits(self):
        self.emit("ldr r2, =0x04000206", "mov r0, #%d" % self.rng.randrange(64), "strh r0, [r2]")

    def wifi_data(self):
        self.emit("ldr r2, =0x%08X" % self.rng.choice((0x04804200, 0x0480C200)))
        self.emit(self.rng.choice(("ldr r1, [r2]", "ldrh r1, [r2]", "strh r1, [r2]")), "tell r1")

    def step(self):
        both = [(self.call, 30), (self.write_routine, 16), (self.load, 10), (self.store, 6),
                (self.ahead, 3), (self.delay, 3), (self.gba_read, 3)]
        if self.cpu == "ARM7":
            choices = both + [(self.own_mode, 4), (self.wifi_power, 3), (self.wifi_waits, 3),
                              (self.wifi_data, 4)]
        elif self.mode == USER:
            choices = both + [(self.leave_user, 20)]
        else:
            choices = both + [(self.dtcm, 6), (self.itcm_size, 4), (self.control, 6),
                              (self.region, 10), (self.permissions, 8), (self.cache_bits, 4),
                              (self.wram, 6), (self.slot_waits, 3), (self.change_mode, 8),
                              (self.user_registers, 2)]
        methods, weights = zip(*choices)
        self.rng.choices(methods, weights)[0]()

    def body(self):
        for n in range(OPERATIONS[self.cpu]):
            self.step()
            if n % 16 == 15:
                self.emit("pool")
        if self.mode == USER:
            self.leave_user()
        self.emit("done")
        return "\n".join(self.lines + ["    .balign 4"] + self.words)


SETUP9 = """
    mov r1, #0                          @ all shared WRAM, to fill both banks
    ldr r0, =0x04000247
    strb r1, [r0]
    routine 0x02140000, 1
    routine 0x02140800, 2
    routine 0x00001100, 3
    routine 0x03000100, 4
    routine 0x03004100, 5
    ldr r0, =0x02150000
    ldr r1, =(THUMB_BX_LR << 16) + THUMB_MOV_R0 + 6
    str r1, [r0]
    signal 1
    pool"""

SETUP7 = """
    await 1
    routine 0x03800100, 7
    routine 0x03804100, 8
    ldr r2, =0x04000304
    mov r0, #3
    strh r0, [r2]
    ldr r2, =0x04804100
    ldr r0, =MOV_R0 + 9
    str r0, [r2]
    ldr r0, =BX_LR
    str r0, [r2, #4]
    pool"""


def program(seed):
    rng = random.Random(seed)
    arm9, arm7 = Program(rng, "ARM9").body(), Program(rng, "ARM7").body()
    return "\n".join(['#include "common.h"', "#ifdef ARM9", "main9:", SETUP9, arm9,
                      "#else", "main7:", SETUP7, arm7, "#endif", ""])
