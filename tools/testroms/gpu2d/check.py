#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the 2D engine programs on the reference and on a core, replays them call for call,
and compares the savestate sections of the 2D engines after every frame. See README.md.

    check.py --ref REFCORE --core CORE [--work DIR] [--replay-option OPTION...] [NAME...]
"""
import argparse
import gzip
import re
import struct
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent / "remap"))

import remap  # noqa: E402

SECTIONS = ("GP2A", "GP2B", "GPUG")
SECTION_HEADER = 16


def sections(path):
    data = path.read_bytes()
    if data[:2] == b"\x1f\x8b":
        data = gzip.decompress(data)
    found, at = {}, 16
    while at + SECTION_HEADER <= len(data):
        size = struct.unpack_from("<I", data, at + 4)[0]
        if size < SECTION_HEADER:
            break
        found[data[at:at + 4].decode("ascii", "replace")] = data[at + SECTION_HEADER:at + size]
        at += size
    return found


def differences(core, ref):
    """One line for each section that differs: its name and the first byte that does."""
    ours, theirs = sections(core), sections(ref)
    out = []
    for name in SECTIONS:
        a, b = ours.get(name, b""), theirs[name]
        if a != b:
            at = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
            out.append("%s byte %d" % (name, at))
    return out


def start(out, name):
    """How the program's replay starts: from the state the recording began with, when it
    left one, else from the cartridge."""
    state = out / "start.state"
    return [str(state)] if state.exists() else ["boot"]


def check(name, ref, core, work, options):
    """None when the core agrees with the reference, else the first difference."""
    out = work / name
    frames = int(re.search(r"^@ frames: (\d+)$", (HERE / "cases" / (name + ".S")).read_text(), re.M).group(1))
    remap.FRAMES = frames
    remap.record(name, ref, out, HERE)
    head, want = remap.table((out / "ref.tsv").read_text())
    rom = out / (name + ".nds")
    origin = start(out, name)
    base = [core, "replay", *origin, str(out / "stream.bin")]
    after = [str(work / "bios")] + (["--rom", str(rom)] if origin == ["boot"] else []) + options
    for count in range(1, frames + 1):
        theirs, ours = out / "ref.state", out / "core.state"
        ours.unlink(missing_ok=True)
        r = remap.sh([ref, "run", "--rom", str(rom), "--frames", str(count), "--final-state", str(theirs)])
        if r.returncode:
            raise remap.Failure("%s: %s" % (Path(ref).name, r.stderr.strip()))
        r = remap.sh(base + [str(count)] + after + ["--final-state", str(ours)], timeout=120)
        if r.returncode:
            lines = [l for l in r.stderr.strip().splitlines() if not l.startswith("nds: resumed")]
            return "frame %d: %s" % (count, "\n    ".join(lines[:3]) or "exit status %d" % r.returncode)
        got_head, got = remap.table(r.stdout)
        for a, b in zip(want, got):
            for column in got_head:
                if column in head and a[column] != b[column]:
                    return "frame %s, %s: reference %s, core %s" % (a["frame"], column, a[column], b[column])
        wrong = differences(ours, theirs)
        if wrong:
            return "after frame %d: %s" % (count, ", ".join(wrong))
    return None


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--ref", required=True, help="refcore built with REFCORE_HOOKS=ON")
    p.add_argument("--core", required=True, help="the core under test (core/nds)")
    p.add_argument("--work", help="keep the ROMs, streams and states here")
    p.add_argument("--replay-option", action="append", default=[],
                   help="given to the core's replay, such as --replay-option=--pause --replay-option=7")
    p.add_argument("names", nargs="*")
    args = p.parse_args()
    ref, core = (str(Path(x).resolve()) for x in (args.ref, args.core))
    names = args.names or remap.cases(HERE)
    temp = None if args.work else tempfile.TemporaryDirectory(prefix="gpu2d-")
    work = Path(args.work or temp.name).resolve()
    remap.zero_bios(work)

    bad = 0
    for name in names:
        try:
            found = check(name, ref, core, work, args.replay_option)
        except remap.Failure as e:
            found = str(e)
        bad += found is not None
        print("%-8s %-10s %s" % ("ok" if found is None else "DIFFERS", name, found or ""), flush=True)
    print("%d programs: %d ok, %d differ" % (len(names), len(names) - bad, bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
