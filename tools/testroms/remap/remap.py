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
import os
import shutil
import struct
import subprocess
import sys
import tempfile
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


class Failure(Exception):
    pass


def cases(suite=HERE):
    return sorted(p.stem for p in (suite / "cases").glob("*.S"))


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


def table(text):
    lines = [l.split("\t") for l in text.splitlines() if not l.startswith("#")]
    return lines[0], [dict(zip(lines[0], l)) for l in lines[1:]]


def writes(stream):
    data = stream.read_bytes()
    for at in range(HEADER_BYTES + struct.unpack_from("<I", data, 12)[0], len(data), RECORD.size):
        kind, _, _, _, _, _, _, addr, _, cpu, value = RECORD.unpack_from(data, at)
        if kind == WRITE:
            yield cpu, addr, value


def check_program(stream):
    """The program ran to its end on the reference and found what it expects."""
    done, wrong = set(), {0: [], 1: []}
    for cpu, addr, value in writes(stream):
        if addr == PORT[cpu] + 0x200:
            wrong[cpu].append(value)
        elif addr == PORT[cpu] + 0x3FC and value == DONE[cpu]:
            done.add(cpu)
    for cpu in (0, 1):
        if wrong[cpu]:
            raise Failure("the reference breaks an `expect` on the %s: found %#x, wanted %#x"
                          % (CPU[cpu], *wrong[cpu][:2]))
        if cpu not in done:
            raise Failure("the %s did not finish in %d frames on the reference" % (CPU[cpu], FRAMES))


def record(name, ref, out, suite=HERE):
    """Builds the program and runs it on the reference: start state, stream, per-frame hashes."""
    out.mkdir(parents=True, exist_ok=True)
    rom = build(name, out, suite)
    argv = [ref, "run", "--rom", str(rom), "--frames", str(FRAMES), "--hash", "all,insns",
            "--out", str(out / "ref.tsv"), "--stream", str(out / "stream.bin"),
            "--stream-start", str(out / "start.state")]
    r = sh(argv)
    # a program that turns the power off ends the run after that frame, with status 1
    if r.returncode and "core requested stop, reason %d\n" % POWER_OFF not in r.stderr:
        raise Failure("%s: %s" % (Path(ref).name, r.stderr.strip()))
    check_program(out / "stream.bin")


def replay(core, out, bios):
    """None when the core agrees with the reference, else the first difference."""
    head, want = table((out / "ref.tsv").read_text())
    r = sh([core, "replay", str(out / "start.state"), str(out / "stream.bin"), str(len(want)), str(bios)],
           timeout=120)
    if r.returncode:
        lines = r.stderr.strip().splitlines()
        return lines[0] if lines else "exit status %d" % r.returncode
    got_head, got = table(r.stdout)
    for a, b in zip(want, got):
        for column in got_head:
            if column in head and a[column] != b[column]:
                return "frame %s, %s: reference %s, core %s" % (a["frame"], column, a[column], b[column])
    if len(got) != len(want):
        return "%d frames, the reference has %d" % (len(got), len(want))
    return None


def zero_bios(work):
    """The replay wants both BIOS images; no program reads them."""
    bios = work / "bios"
    bios.mkdir(parents=True, exist_ok=True)
    (bios / "bios9.bin").write_bytes(bytes(4096))
    (bios / "bios7.bin").write_bytes(bytes(16384))
    return bios


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--ref", required=True, help="refcore built with REFCORE_HOOKS=ON")
    p.add_argument("--core", required=True, help="the core under test: CORE replay STATE STREAM FRAMES BIOSDIR")
    p.add_argument("--suite", help="a directory with its own cases/ and known.tsv")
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
            found = replay(core, out, bios)
        except Failure as e:
            return name, "BROKEN", str(e)
        finally:
            # a start state is 18 MB, a stream may be more
            if temp:
                (out / "start.state").unlink(missing_ok=True)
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
