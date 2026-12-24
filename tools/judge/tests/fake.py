#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A tiny program that speaks the judge protocol (../PROTOCOL.md), for tests.

It "emulates" a machine whose every byte is a fixed function of the frame number,
so `run`, `trace` and `dumpstate` agree with each other. `--fake KEY[=VALUE]`
plants one kind of misbehaviour; `KEY=VALUE@TEXT` applies it only when the
--state path contains TEXT.
"""
import os
import signal
import struct
import sys
import time

MASK = (1 << 64) - 1
P1, P2, P3, P4, P5 = (0x9E3779B185EBCA87, 0xC2B2AE3D27D4EB4F, 0x165667B19E3779F9,
                      0x85EBCA77C2B2AE63, 0x27D4EB2F165667C5)


def _rot(v, n):
    return ((v << n) | (v >> (64 - n))) & MASK


def _round(acc, v):
    return (_rot((acc + v * P2) & MASK, 31) * P1) & MASK


def xxh64(data, seed=0):
    data = bytes(data)
    n, at = len(data), 0
    if n >= 32:
        v = [(seed + P1 + P2) & MASK, (seed + P2) & MASK, seed, (seed - P1) & MASK]
        while at + 32 <= n:
            for i, word in enumerate(struct.unpack_from("<4Q", data, at)):
                v[i] = _round(v[i], word)
            at += 32
        h = (_rot(v[0], 1) + _rot(v[1], 7) + _rot(v[2], 12) + _rot(v[3], 18)) & MASK
        for x in v:
            h = ((h ^ _round(0, x)) * P1 + P4) & MASK
    else:
        h = (seed + P5) & MASK
    h = (h + n) & MASK
    while at + 8 <= n:
        h ^= _round(0, struct.unpack_from("<Q", data, at)[0])
        h = (_rot(h, 27) * P1 + P4) & MASK
        at += 8
    if at + 4 <= n:
        h ^= (struct.unpack_from("<I", data, at)[0] * P1) & MASK
        h = (_rot(h, 23) * P2 + P3) & MASK
        at += 4
    while at < n:
        h ^= (data[at] * P5) & MASK
        h = (_rot(h, 11) * P1) & MASK
        at += 1
    h ^= h >> 33
    h = (h * P2) & MASK
    h ^= h >> 29
    h = (h * P3) & MASK
    return h ^ (h >> 32)


def hx(data):
    return "%016x" % xxh64(data)


GROUP_COLUMNS = {
    "cpu": "arm9_r15 arm9_cpsr arm9_regs arm9_bank arm7_r15 arm7_cpsr arm7_regs arm7_bank",
    "fb": "fb_top fb_bottom",
    "audio": "audio_n audio",
    "audioraw": "audioraw_n audioraw",
    "events": "events_n events",
    "insns": "arm9_insns_n arm9_insns arm7_insns_n arm7_insns",
}
MEMORIES = ["mainram", "swram", "wram7", "itcm", "dtcm", "palette", "oam"]
KINDS = {"irq_set": 1, "irq_taken": 2, "dma_start": 3, "scheduler": 4, "io_write": 5}
PER_FRAME = {9: 20, 7: 10}


class Fake:
    def __init__(self, opts, faults):
        self.o = opts
        self.f = faults

    def has(self, key):
        return key in self.f

    def num(self, key, default=None):
        return int(self.f[key]) if key in self.f else default

    # ---- the machine -------------------------------------------------------

    def insn_fault(self):
        """(frame, cpu, index in frame, register) of a wrong result."""
        if not self.has("insn"):
            return None
        return tuple(int(x) for x in self.f["insn"].split(":"))

    def memory(self, name, frame):
        d = bytearray((i * 7 + len(name) * 13) & 0xFF for i in range(256))
        struct.pack_into("<I", d, 0, frame)
        if name == "mainram":
            fault = self.insn_fault()
            if fault and frame >= fault[0]:
                d[64] ^= 1
            if self.has("mem") and frame >= self.num("mem"):
                d[128] ^= 0x55
        return bytes(d)

    def vram(self, bank, frame):
        return bytes([(ord(bank) + frame) & 0xFF]) * 32

    def screen(self, name, frame):
        d = bytearray(struct.pack("<I", 0xFF000000 + frame + len(name))) * (256 * 192)
        if name == "fb_top" and self.num("pixel") == frame:
            d[(100 * 256 + 37) * 4] ^= 0x10
        return bytes(d)

    def audio(self, raw, frame):
        d = bytearray(struct.pack("<32h", *[(frame * 3 + i + raw) % 200 - 100 for i in range(32)]))
        if self.num("sample") == frame:
            d[10] ^= 0x04
        return bytes(d)

    def state(self, frame):
        body = self.memory("mainram", frame) + struct.pack("<I", frame)
        return b"MELN" + bytes(12) + b"NDSG" + struct.pack("<I", len(body) + 16) + bytes(8) + body

    def records(self, frame, traced=False):
        """The instruction records of one frame, both CPUs interleaved."""
        out = []
        count = {9: PER_FRAME[9] * frame, 7: PER_FRAME[7] * frame}
        fault = self.insn_fault()
        for i in range(30):
            cpu = 7 if i % 3 == 2 else 9
            k = count[cpu] - PER_FRAME[cpu] * frame
            index = count[cpu]
            count[cpu] += 1
            regs = [(cpu * 1000003 + index * 31 + r) & 0xFFFFFFFF for r in range(16)]
            pc = 0x02000000 + index * 4
            regs[15] = pc + 8
            if fault and cpu == fault[1] and (frame > fault[0] or (frame == fault[0] and k > fault[2])):
                regs[fault[3]] ^= 1
            if traced and self.has("trace_other") and i == 4:
                regs[0] ^= 2
            ts = frame * 1000 + i * 2  # system cycles
            # halt7=F:K: that ARM7 instruction waits 500 cycles, on whichever side has it.
            # wake7=F: the wait ends a cycle later. slow=F:CPU:K: that instruction
            # costs a cycle more, which every later record of its CPU carries.
            if self.has("halt7"):
                hf, hk = (int(x) for x in self.f["halt7"].split(":"))
                if cpu == 7 and frame == hf and k > hk:
                    ts += 500 + (self.num("wake7") == frame)
            if self.has("slow"):
                sf, scpu, sk = (int(x) for x in self.f["slow"].split(":"))
                if cpu == scpu and frame == sf and k > sk:
                    ts += 1
            if cpu == 9:
                ts *= 2  # the ARM9 counts twice as fast
            out.append(struct.pack("<QQII16IIBBH", index, ts, pc, 0xE0800000 + index, *regs, 0x1F, cpu, 0, 0))
        return out

    def events(self, frame):
        """(arm9 count, arm7 count, ts, kind, a, b, c, d) of one frame."""
        c9, c7 = PER_FRAME[9] * frame, PER_FRAME[7] * frame
        dma = 0x02000080  # covers the byte the "mem" fault changes
        last7 = c7 + 9
        if self.has("halt7"):
            hf, hk = (int(x) for x in self.f["halt7"].split(":"))
            if frame == hf:
                last7 = c7 + hk + 1  # still halted
        value = 1 + (self.num("halt_event") == frame)
        return [
            (c9 + 1, c7, frame * 1000 + 1, "scheduler", 0, 0, frame, 0),
            (c9 + 5, c7 + 2, frame * 1000 + 9, "dma_start", 0, 0x02002000, dma, 0x84000040),
            (c9 + 18, last7, frame * 1000 + 50, "io_write", 0x20, 0x04000208, value, 0),
        ]

    # ---- run ---------------------------------------------------------------

    def header(self, groups):
        cols = "frame nds_frame lag lines arm9_ts arm7_ts sys_ts".split()
        for g in groups:
            cols += GROUP_COLUMNS.get(g, g).split()
        return cols

    def record(self, i, groups):
        v = {"frame": str(i), "nds_frame": str(i + 100), "lag": "0", "lines": "263",
             "arm9_ts": str(i * 2000 + 2000), "arm7_ts": str(i * 1000 + 1000), "sys_ts": str(i * 1000 + 1000)}
        for cpu in (9, 7):
            v["arm%d_r15" % cpu] = "%08X" % (0x02000000 + i + cpu)
            v["arm%d_cpsr" % cpu] = "0000001F"
            v["arm%d_regs" % cpu] = hx(b"regs%d-%d" % (cpu, i))
            v["arm%d_bank" % cpu] = hx(b"bank%d-%d" % (cpu, i))
        for name in MEMORIES:
            v[name] = hx(self.memory(name, i))
        v["vram"] = hx(b"".join(self.vram(b, i) for b in "abcdefghi"))
        v["io"] = hx(b"io%d" % i)
        v["fb_top"], v["fb_bottom"] = hx(self.screen("fb_top", i)), hx(self.screen("fb_bottom", i))
        for name, raw in (("audio", 0), ("audioraw", 1)):
            data = self.audio(raw, i)
            v[name + "_n"], v[name] = str(len(data) // 4), hx(data)
        v["state"] = hx(self.state(i))
        v["unsaved"] = hx(b"unsaved")
        events = self.events(i)
        v["events_n"] = str(len(events))
        v["events"] = hx(b"".join(struct.pack("<Q6I", e[2], KINDS[e[3]], *e[4:], 0) for e in events))
        recs = self.records(i)
        for cpu in (9, 7):
            mine = [r for r in recs if r[92] == cpu]
            v["arm%d_insns_n" % cpu] = str(len(mine))
            v["arm%d_insns" % cpu] = hx(b"".join(mine))
        return v

    def run(self):
        out = sys.stdout.buffer

        def line(text):
            out.write(text if isinstance(text, bytes) else text.encode())
            out.write(b"\n")
            out.flush()

        groups = self.o["hash"].split(",")
        if self.has("stderr"):
            sys.stderr.write("x" * self.num("stderr"))
            sys.stderr.flush()
        if self.has("silent"):
            return
        line(self.f.get("magic", "# judge-run v1"))
        line("# firmware_sha256 " + self.f.get("fw", "ab" * 32))
        line("# start " + self.f.get("startline", "div=0 key=007F03FF"))
        cols = self.header(groups)
        if self.has("drop_col"):
            cols = [c for c in cols if c != self.f["drop_col"]]
        if self.has("extra_col"):
            cols = cols + ["surprise"]
        if self.has("dup_col"):
            cols = cols + [cols[-1]]
        line("\t".join(cols))
        if self.has("header_only"):
            return
        frames = int(self.o["frames"])
        for i in range(frames):
            if self.num("early") == i:
                return
            if self.num("crash") == i:
                os.kill(os.getpid(), signal.SIGSEGV)
            if self.num("stall") == i:
                time.sleep(3600)
            v = self.record(i, groups)
            v["surprise"] = "1"
            if self.has("diff") and self.num("diff") == i:
                v["mainram"] = "0123456789abcdef"
            for key, bad in (("dash", "-"), ("blank", ""), ("emptyhash", "ef46db3751d8e999"), ("badhex", "none")):
                if self.has(key):
                    v[self.f[key]] = bad
            if self.has("zero_n"):
                v[self.f["zero_n"] + "_n"] = "0"
            if self.has("nonascii"):
                v[self.f["nonascii"]] = "NONASCII"
            text = "\t".join(v[c] for c in cols).encode()
            if self.has("nonascii"):
                text = text.replace(b"NONASCII", bytes([int(self.f.get("byte", "200"))]) * 16)
            if self.has("partial") and i == frames - 1:
                out.write(text)
                out.flush()
                return
            line(text)
        if self.has("extra"):
            line("%d\tmore" % frames)
        line("# final_state\t0000000000000000\t0")
        if self.has("stall_end"):
            time.sleep(3600)

    # ---- trace -------------------------------------------------------------

    def trace(self):
        first, end = int(self.o["from"]), int(self.o["to"])
        if self.has("events") and not self.has("noevents"):
            pass
        data = b"RCTRACE1" + struct.pack("<II", 96, 0)
        recs = []
        for frame in range(first, end):
            recs += self.records(frame, traced=True)
        if self.has("trace_short"):
            recs = recs[: self.num("trace_short")]
        if self.has("trace_empty"):
            recs = []
        data += b"".join(recs)
        if self.has("trace_cut"):
            data = data[: -self.num("trace_cut")]
        sys.stdout.buffer.write(data)
        sys.stdout.flush()
        if "events" in self.o and not self.has("noevents"):
            lines = ["# arm9_insns\tarm7_insns\tsys_ts\tkind\ta\tb\tc\td"]
            for frame in range(first, end):
                for e in self.events(frame):
                    lines.append("%d\t%d\t%d\t%s\t%08X\t%08X\t%08X\t%08X" % e)
            if self.has("events_short"):
                lines = lines[:-1]
            with open(self.o["events"], "w") as out:
                out.write("\n".join(lines) + "\n")

    # ---- dumpstate ---------------------------------------------------------

    def dumpstate(self):
        frame = int(self.o["at"]) - 1
        d = self.o["dir"]
        os.makedirs(d, exist_ok=True)
        files = {name + ".bin": self.memory(name, frame) for name in MEMORIES}
        files.update({"vram_%s.bin" % b: self.vram(b, frame) for b in "abcdefghi"})
        files["fb_top.bin"] = self.screen("fb_top", frame)
        files["fb_bottom.bin"] = self.screen("fb_bottom", frame)
        files["firmware.bin"] = b"firmware"
        files["audio.bin"] = self.audio(0, frame)
        files["audioraw.bin"] = self.audio(1, frame)
        files["state.mln"] = self.state(frame)
        files["regs.txt"] = b"frame %d\narm9 R0 00000000\n" % frame
        files["io.tsv"] = b"arm9:04000208\t00000001\n"
        for name, data in files.items():
            if self.f.get("nodump") == name:
                continue
            if self.f.get("dump_other") == name:
                data = bytes([data[0] ^ 1]) + data[1:]
            with open(os.path.join(d, name), "wb") as out:
                out.write(data)


def main():
    command, rest = sys.argv[1], sys.argv[2:]
    opts, faults = {}, []
    for key, value in zip(rest[::2], rest[1::2]):
        if key == "--fake":
            faults.append(value)
        else:
            opts[key[2:]] = value
    chosen = {}
    for item in faults:
        item, _, only = item.partition("@")
        if only and only not in opts.get("state", ""):
            continue
        key, _, value = item.partition("=")
        chosen[key] = value
    fake = Fake(opts, chosen)
    getattr(fake, command)()
    if fake.has("exit"):
        sys.stdout.flush()
        sys.exit(fake.num("exit"))


if __name__ == "__main__":
    main()
