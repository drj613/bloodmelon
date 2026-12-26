#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the display capture programs on the reference, then replays each on a core with every
frame drawn, with none and with some of them. See README.md.

    check.py --ref REFCORE --core CORE [--work DIR] [--jobs N] [NAME...]
"""
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent / "remap"))

import remap  # noqa: E402

# What `replay --draw` takes: every frame, none, none on a console without a picture, and
# two choices at random.
WISHES = ("all", "skip", "none", "1", "2")


def record(name, ref, out, suite=HERE):
    """Runs the program on the reference, for its stream, hashes and last savestate."""
    remap.record(name, ref, out, suite)
    source = (suite / "cases" / (name + ".S")).read_text()
    stop = re.search(r"^@ stops: (.+)$", source, re.M)
    (out / "stop.txt").write_text(stop.group(1) if stop else "")
    remap.checked([ref, "run", "--rom", str(out / (name + ".nds")), "--frames",
                   str(remap.frames(name, suite)), "--final-state", str(out / "ref.state")])


def replay_once(core, out, name, bios, wish, stops):
    """None when the core agrees with the reference, else the first difference."""
    ours = out / "core.state"
    ours.unlink(missing_ok=True)
    found = remap.replay(core, out, name, bios, ["--draw", wish, "--final-state", str(ours)])
    if stops and wish != "all" and stops in (found or ""):
        return None
    if stops and wish in ("skip", "none"):
        return found or "it did not stop"
    return found or ", ".join(remap.differences(ours, out / "ref.state")) or None


def replay(core, out, name, bios):
    """None when the core agrees each time, else a line for each choice of frames that differs."""
    stops = (out / "stop.txt").read_text()
    found = [(wish, replay_once(core, out, name, bios, wish, stops)) for wish in WISHES]
    return "\n    ".join("--draw %s: %s" % x for x in found if x[1]) or None


if __name__ == "__main__":
    sys.exit(remap.main(HERE, __doc__, record, replay))
