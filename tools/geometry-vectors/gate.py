#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The whole check of core/geometry: builds the reference recorder, draws the constructed
vectors, compares, plants errors, runs blood-check and counts against the reference."""

import argparse
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True

from run import HERE, blood_build, build, copy_package, count_in_turn, run


def command(*words: object) -> int:
    return subprocess.run([str(w) for w in words], stdin=subprocess.DEVNULL).returncode


def step(name: str) -> None:
    print(f"\n== {name}", flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory")
    parser.add_argument("--melonds", type=Path, required=True,
                        help="melonDS source tree at the commit in README.md")
    args = parser.parse_args()
    work = args.work.resolve()
    failed = []

    step("reference recorder")
    recorder_build = work / "recorder"
    if command("cmake", "-S", HERE, "-B", recorder_build, "--log-level=WARNING",
               f"-DMELONDS_SRC={args.melonds.resolve()}") \
            or command("cmake", "--build", recorder_build, "--parallel", 1, "--target", "g3dvec"):
        return 1
    recorder = recorder_build / "g3dvec"

    step("constructed vectors")
    directory = work / "vectors"
    directory.mkdir(parents=True, exist_ok=True)
    for stale in directory.glob("*.g3d"):
        stale.unlink()
    if command(recorder, "gen", directory / "c"):
        return 1
    vectors = sorted(str(f) for f in directory.glob("*.g3d"))

    step("compare")
    checker = build(work / "checker")
    if run(checker, vectors).returncode:
        failed.append("compare")

    step("planted errors")
    if command(sys.executable, HERE / "plant.py", "--work", work / "plants", *vectors):
        failed.append("planted errors")

    step("blood-check --strict")
    lint = work / "blood-check"
    copy_package(HERE.parent / "blood-check", lint)
    blood_build(lint, ["-o", str(work / "blood-check.bin")])
    sources = sorted([*(HERE.parent.parent / "core" / "geometry").glob("*.blood"),
                      *(HERE / "check").glob("*.blood")])
    if command(work / "blood-check.bin", "--strict", *sources):
        failed.append("blood-check")
    else:
        print(f"{len(sources)} files, no findings")

    step("speed")
    count_in_turn(checker, recorder, vectors, 5, "constructed vectors")

    print(f"\n{'gate failed: ' + ', '.join(failed) if failed else 'gate passed'}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
