#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds DS programs that change the memory map while they run, records them on the
reference and replays them on another core. See README.md.

    remap.py --ref REFCORE --core CORE [--suite DIR] [--work DIR] [--jobs N] [--all | NAME...]

Without names, the programs of the everyday suite run. A name is a file in cases/ without
its suffix, or gen-SEED. With --suite, the programs are those of DIR/cases, all of them run
by default, and DIR/known.tsv lists their expected differences.
"""
import argparse
import concurrent.futures
import gzip
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE))

import gen  # noqa: E402

FRAMES = 4
# `Platform::StopReason::PowerOff` of the reference.
POWER_OFF = 4
SEEDS = range(1, 41)
# The fewest programs that catch every plant of plants.py, which checks that they still do.
EVERYDAY = ["dtcm", "itcm", "modes", "pu_exec", "wifi_waits", "gen-15", "gen-18"]

ARM9_BASE, ARM7_BASE = 0x02000000, 0x02380000
# The report ports of common.h, and what the programs write there when they end.
PORT = {0: 0x05000000, 1: 0x06000000}
DONE = {0: 0x600D0009, 1: 0x600D0007}
CPU = {0: "ARM9", 1: "ARM7"}
# The records of a boundary stream (tools/refcore/STREAM.md).
WRITE = 5
RECORD = struct.Struct("<BBBBB3xQQIIII")
HEADER_BYTES = 24
SECTION_HEADER = 16


class Failure(Exception):
    pass


def cases(suite=HERE):
    return sorted(p.stem for p in (suite / "cases").glob("*.S"))


def frames(name, suite=HERE):
    """What the program's `@ frames: N` line says it takes, or FRAMES."""
    source = suite / "cases" / (name + ".S")
    line = source.exists() and re.search(r"^@ frames: (\d+)$", source.read_text(), re.M)
    return int(line.group(1)) if line else FRAMES


def known(suite=HERE):
    """name -> how the core's message starts, for the differences that are expected."""
    path = suite / "known.tsv"
    rows = {}
    for line in path.read_text().splitlines() if path.exists() else []:
        if line and not line.startswith("#"):
            name, message = line.split("\t")
            rows[name] = message
    return rows


def sh(argv, **kw):
    return subprocess.run(argv, capture_output=True, text=True, stdin=subprocess.DEVNULL, **kw)


def checked(argv):
    r = sh(argv)
    if r.returncode:
        raise Failure("%s: %s" % (Path(argv[0]).name, r.stderr.strip()))


def assemble(source, define, cpu, arch, base, out):
    obj, image = out / (define + ".o"), out / (define + ".bin")
    checked(["clang", "--target=%s-none-eabi" % arch, "-mcpu=%s" % cpu, "-c", "-D" + define,
             "-I", str(HERE), str(source), "-o", str(obj)])
    checked(["ld.lld", "-Ttext=0x%08x" % base, "-e", "_start", "--oformat=binary",
             str(obj), "-o", str(image)])
    data = image.read_bytes()
    return data + bytes(-len(data) % 512)


def build(name, out, suite=HERE):
    """Writes out/NAME.nds: a cartridge header, then one binary for each CPU."""
    if name.startswith("gen-"):
        source = out / (name + ".S")
        source.write_text(gen.program(int(name[4:])))
    else:
        source = suite / "cases" / (name + ".S")
    arm9 = assemble(source, "ARM9", "arm946e-s", "armv5te", ARM9_BASE, out)
    arm7 = assemble(source, "ARM7", "arm7tdmi", "armv4t", ARM7_BASE, out)
    header = bytearray(0x200)
    header[0:16] = b"REMAP".ljust(12, b"\0") + b"####"
    struct.pack_into("<8I", header, 0x20,
                     0x200, ARM9_BASE, ARM9_BASE, len(arm9),
                     0x200 + len(arm9), ARM7_BASE, ARM7_BASE, len(arm7))
    struct.pack_into("<2I", header, 0x80, 0x200 + len(arm9) + len(arm7), 0x200)
    image = bytes(header) + arm9 + arm7
    rom = out / (name + ".nds")
    # melonDS refuses a smaller cartridge
    rom.write_bytes(image + bytes(max(0x1000 - len(image), 0)))
    return rom


REPLAY_FIELDS = frozenset(("frame lines arm9_ts arm7_ts sys_ts arm9_r15 arm9_cpsr arm9_regs "
                           "arm9_bank arm7_r15 arm7_cpsr arm7_regs arm7_bank mainram swram "
                           "wram7 itcm dtcm vram palette oam arm9_insns_n arm9_insns "
                           "arm7_insns_n arm7_insns").split())


def table(text, *, replay=False):
    """A reference also reports fields such as audio that replay does not emit."""
    lines = [line.split("\t") for line in text.splitlines() if not line.startswith("#")]
    if len(lines) < 2:
        raise Failure("no frames in the result")
    header = lines[0]
    if len(header) != len(set(header)) or "" in header:
        raise Failure("duplicate or empty column name")
    missing = REPLAY_FIELDS.difference(header)
    if missing:
        raise Failure("missing replay columns: " + ", ".join(sorted(missing)))
    if replay and set(header) != REPLAY_FIELDS:
        raise Failure("unexpected replay columns: " + ", ".join(sorted(set(header) - REPLAY_FIELDS)))
    rows = []
    for i, line in enumerate(lines[1:]):
        if len(line) != len(header) or "" in line:
            raise Failure("frame %d has missing or extra values" % i)
        row = dict(zip(header, line))
        if row["frame"] != str(i):
            raise Failure("expected frame %d, got %s" % (i, row["frame"]))
        rows.append(row)
    return header, rows


def compare_frames(want, text):
    head, got = table(text, replay=True)
    for a, b in zip(want, got):
        for column in head:
            if a[column] != b[column]:
                return "frame %s, %s: reference %s, core %s" % (a["frame"], column, a[column], b[column])
    if len(got) != len(want):
        return "%d frames, the reference has %d" % (len(got), len(want))
    return None


def state_bytes(path):
    try:
        data = path.read_bytes()
    except OSError as e:
        raise Failure(str(e)) from e
    if data[:2] == b"\x1f\x8b":
        try:
            data = gzip.decompress(data)
        except (OSError, EOFError, zlib.error) as e:
            raise Failure("%s: %s" % (path, e)) from e
    if len(data) < 32 or data[:4] != b"MELN" or struct.unpack_from("<I", data, 8)[0] != len(data):
        raise Failure("%s: wrong savestate header or length" % path)
    return data


def sections(data):
    """The sections of a savestate, without their headers."""
    found, at = {}, 16
    while at < len(data):
        if at + SECTION_HEADER > len(data):
            raise Failure("truncated savestate section at byte %d" % at)
        size = struct.unpack_from("<I", data, at + 4)[0]
        if size < SECTION_HEADER or size > len(data) - at:
            raise Failure("bad savestate section length at byte %d" % at)
        name = data[at:at + 4].decode("ascii", "replace")
        if name in found:
            raise Failure("repeated savestate section " + name)
        found[name] = data[at + SECTION_HEADER:at + size]
        at += size
    return found


def differences(core, ref, names=None):
    """One line for each section that differs: its name and the first byte that does. The
    sections are those of `ref`, or `names`."""
    core_data, ref_data = state_bytes(core), state_bytes(ref)
    ours, theirs = sections(core_data), sections(ref_data)
    out = []
    for name in names if names is not None else dict.fromkeys([*theirs, *ours]):
        if name not in theirs or name not in ours:
            out.append("missing section %s in %s" % (name, "reference" if name not in theirs else "core"))
            continue
        a, b = ours[name], theirs[name]
        if a != b:
            at = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
            out.append("%s byte %d" % (name, at))
    if names is None and not out and core_data != ref_data:
        out.append("different savestate header or section order")
    return out


def writes(stream):
    data = stream.read_bytes()
    if len(data) < HEADER_BYTES or data[:8] != b"RCSTRM01":
        raise Failure("invalid stream header")
    size, names = struct.unpack_from("<II", data, 8)
    first = HEADER_BYTES + names
    if size != RECORD.size or first > len(data) or (len(data) - first) % RECORD.size:
        raise Failure("invalid stream record size or length")
    for at in range(first, len(data), RECORD.size):
        kind, _, _, _, _, _, _, addr, _, cpu, value = RECORD.unpack_from(data, at)
        if kind == WRITE:
            if cpu not in CPU:
                raise Failure("unknown CPU %d in stream at byte %d" % (cpu, at))
            yield cpu, addr, value


def check_program(stream, frames):
    """The program ran to its end on the reference and found what it expects."""
    done, wrong = set(), {0: [], 1: []}
    for cpu, addr, value in writes(stream):
        if addr == PORT[cpu] + 0x200:
            wrong[cpu].append(value)
        elif addr == PORT[cpu] + 0x3FC and value == DONE[cpu]:
            done.add(cpu)
    for cpu in (0, 1):
        if wrong[cpu]:
            if len(wrong[cpu]) < 2:
                raise Failure("incomplete expect result from the %s" % CPU[cpu])
            raise Failure("the reference breaks an `expect` on the %s: found %#x, wanted %#x"
                          % (CPU[cpu], *wrong[cpu][:2]))
        if cpu not in done:
            raise Failure("the %s did not finish in %d frames on the reference" % (CPU[cpu], frames))


def record(name, ref, out, suite=HERE):
    """Builds the program and runs it on the reference: stream and per-frame hashes."""
    out.mkdir(parents=True, exist_ok=True)
    rom = build(name, out, suite)
    count = frames(name, suite)
    argv = [ref, "run", "--rom", str(rom), "--frames", str(count), "--hash", "all,insns",
            "--out", str(out / "ref.tsv"), "--stream", str(out / "stream.bin")]
    r = sh(argv)
    # a program that turns the power off ends the run after that frame, with status 1
    if r.returncode and "core requested stop, reason %d\n" % POWER_OFF not in r.stderr:
        raise Failure("%s: %s" % (Path(ref).name, r.stderr.strip()))
    _, rows = table((out / "ref.tsv").read_text())
    if len(rows) != count:
        raise Failure("the reference returned %d frames, expected %d" % (len(rows), count))
    check_program(out / "stream.bin", count)


def replay(core, out, name, bios, options=()):
    """None when the core agrees with the reference, else the first difference."""
    _, want = table((out / "ref.tsv").read_text())
    r = sh([core, "replay", "boot", str(out / "stream.bin"), str(len(want)), str(bios),
            "--rom", str(out / (name + ".nds")), *options], timeout=120)
    if r.returncode:
        lines = r.stderr.strip().splitlines()
        return lines[0] if lines else "exit status %d" % r.returncode
    return compare_frames(want, r.stdout)


def zero_bios(work):
    """The replay wants both BIOS images; no program reads them."""
    bios = work / "bios"
    bios.mkdir(parents=True, exist_ok=True)
    (bios / "bios9.bin").write_bytes(bytes(4096))
    (bios / "bios7.bin").write_bytes(bytes(16384))
    return bios


def main(suite=None, description=__doc__, record=record, replay=replay):
    """A suite with a check of its own calls this with its directory and its own `record` and
    `replay`."""
    p = argparse.ArgumentParser(description=description, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--ref", required=True, help="refcore built with REFCORE_HOOKS=ON")
    p.add_argument("--core", required=True, help="the core under test: CORE replay boot STREAM FRAMES BIOSDIR --rom ROM")
    p.add_argument("--suite", default=suite, help="a directory with its own cases/ and known.tsv")
    p.add_argument("--work", help="keep the ROMs and streams here")
    p.add_argument("--jobs", type=int, default=2)
    p.add_argument("--all", action="store_true", help="every case and %d generated programs" % len(SEEDS))
    p.add_argument("names", nargs="*")
    args = p.parse_args()
    for program in (args.ref, args.core):
        if not shutil.which(program):
            p.error("%s is not a program" % program)
    ref, core = (str(Path(shutil.which(x)).resolve()) for x in (args.ref, args.core))
    suite = Path(args.suite).resolve() if args.suite else HERE
    if args.suite:
        names = cases(suite) if args.all else args.names or cases(suite)
    else:
        names = cases(suite) + ["gen-%d" % s for s in SEEDS] if args.all else args.names or EVERYDAY
    if not names:
        p.error("%s has no cases" % suite)

    temp = None if args.work else tempfile.TemporaryDirectory(prefix="remap-")
    work = Path(args.work or temp.name).resolve()
    bios = zero_bios(work)
    expected = known(suite)

    def one(name):
        out = work / name
        try:
            record(name, ref, out, suite)
            found = replay(core, out, name, bios)
        except Failure as e:
            return name, "BROKEN", str(e)
        finally:
            # a stream is large
            if temp:
                (out / "stream.bin").unlink(missing_ok=True)
        if name in expected:
            if found and found.startswith(expected[name]):
                return name, "known", found
            return name, "CHANGED", "known.tsv has `%s`, got `%s`" % (expected[name], found)
        return (name, "ok", "") if found is None else (name, "DIFFERS", found)

    count = {}
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for name, verdict, detail in pool.map(one, names):
            count[verdict] = count.get(verdict, 0) + 1
            print("%-8s %-16s %s" % (verdict, name, detail), flush=True)
    print("%d programs: %s" % (len(names), ", ".join("%d %s" % (n, v) for v, n in sorted(count.items()))))
    return 0 if set(count) <= {"ok", "known"} else 1


if __name__ == "__main__":
    sys.exit(main())
