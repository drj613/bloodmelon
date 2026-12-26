#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the 2D engine programs on the reference and on a core, replays them call for call,
and compares the savestate sections of the 2D engines and the picture after every frame.
See README.md.

    check.py --ref REFCORE --core CORE [--work DIR] [--replay-option OPTION...] [NAME...]
"""
import argparse
import struct
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
# A --draw seed whose skipped and drawn frames fall where kept.S needs them.
WISH_SEED = "10"
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent / "remap"))

import remap  # noqa: E402

SECTIONS = ("GP2A", "GP2B", "GPUG")
SCREENS = ("fb_top", "fb_bottom")
SCREEN_BYTES = 256 * 192 * 4
MASK = (1 << 64) - 1
P1, P2, P3, P4 = 0x9E3779B185EBCA87, 0xC2B2AE3D27D4EB4F, 0x165667B19E3779F9, 0x85EBCA77C2B2AE63


def mixed(lane, words):
    for word in words:
        lane = (lane + word * P2) & MASK
        lane = ((lane << 31 | lane >> 33) * P1) & MASK
    return lane


def screen_hash(screen):
    """XXH64 with seed 0, as refcore hashes a screen. Its bytes fill the four lanes evenly."""
    words = struct.unpack("<%dQ" % (len(screen) // 8), screen)
    lanes = [mixed(first & MASK, words[n::4]) for n, first in enumerate((P1 + P2, P2, 0, -P1))]
    h = sum(lane << n | lane >> (64 - n) for lane, n in zip(lanes, (1, 7, 12, 18)))
    for lane in lanes:
        h = ((h ^ mixed(0, [lane])) * P1 + P4) & MASK
    h = (h + len(screen)) & MASK
    h = ((h ^ h >> 33) * P2) & MASK
    h = ((h ^ h >> 29) * P3) & MASK
    return "%016x" % (h ^ h >> 32)


def start(out, name):
    """How the program's replay starts: from the state the recording began with, when it
    left one, else from the cartridge."""
    state = out / "start.state"
    return [str(state)] if state.exists() else ["boot"]


def check(name, ref, core, work, options):
    """None when the core agrees with the reference, else the first difference."""
    out = work / name
    frames = remap.frames(name, HERE)
    remap.record(name, ref, out, HERE)
    head, want = remap.table((out / "ref.tsv").read_text())
    if len(want) != frames or not set(SCREENS).issubset(head):
        raise remap.Failure("the reference must have both screen hashes for all %d frames" % frames)
    rom = out / (name + ".nds")
    origin = start(out, name)
    after = [str(work / "bios")] + (["--rom", str(rom)] if origin == ["boot"] else [])
    theirs, ours, picture = out / "ref.state", out / "core.state", out / "core.picture"

    def replay(count, *draw):
        """None when the core's first `count` frames, and what they leave, are the reference's."""
        argv = [core, "replay", *origin, str(out / "stream.bin"), str(count), *after, *options, *draw,
                "--final-state", str(ours)]
        # a frame that is not drawn has no picture
        pictures = "--draw" not in argv
        if pictures:
            argv += ["--picture", str(picture)]
        ours.unlink(missing_ok=True)
        picture.unlink(missing_ok=True)
        r = remap.sh(argv, timeout=120)
        if r.returncode:
            lines = [l for l in r.stderr.strip().splitlines() if not l.startswith("nds: resumed")]
            return "\n    ".join(lines[:3]) or "exit status %d" % r.returncode
        found = remap.compare_frames(want[:count], r.stdout)
        if found:
            return found
        wrong = remap.differences(ours, theirs, SECTIONS)
        if pictures:
            pixels = picture.read_bytes()
            if len(pixels) != SCREEN_BYTES * 2:
                return "wrong picture size: %d bytes" % len(pixels)
            wrong += [screen for screen, at in zip(SCREENS, (0, SCREEN_BYTES))
                      if screen_hash(pixels[at:at + SCREEN_BYTES]) != want[count - 1][screen]]
        return ", ".join(wrong) or None

    for count in range(1, frames + 1):
        r = remap.sh([ref, "run", "--rom", str(rom), "--frames", str(count), "--final-state", str(theirs)])
        # a program that turns the power off ends the run after that frame, with status 1
        if r.returncode and "core requested stop, reason %d\n" % remap.POWER_OFF not in r.stderr:
            raise remap.Failure("%s: %s" % (Path(ref).name, r.stderr.strip()))
        found = replay(count)
        if found:
            return "after %d frames: %s" % (count, found)
    if "--draw" not in options:
        # what a frame that is not drawn leaves behind shows in the frames drawn after it
        found = replay(frames, "--draw", WISH_SEED)
        if found:
            return "with --draw %s: %s" % (WISH_SEED, found)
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
