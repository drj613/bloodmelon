#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the checker of core/geometry in a scratch workspace and runs it.

A path dependency must lie in one workspace with its user, so the packages and the
checker are copied side by side under the work directory.
"""

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
CORE = HERE.parent.parent / "core"
MEMBERS = (("geometry", CORE / "geometry"), ("render3d", CORE / "render3d"),
           ("check", HERE / "check"))


def blood_build(directory: Path, arguments: list[str]) -> None:
    env = dict(os.environ, BLOOD_QUERY_V2_COLD="1")
    subprocess.run(["blood", "build", "--release", *arguments], cwd=directory, env=env,
                   stdin=subprocess.DEVNULL, check=True)


def copy_package(source: Path, target: Path) -> None:
    target.mkdir(parents=True, exist_ok=True)
    # "?" leaves out the ".blood" cache directory, which the pattern would match
    for stale in target.glob("?*.blood"):
        stale.unlink()
    for file in source.glob("?*.blood"):
        shutil.copy(file, target / file.name)


def build(work: Path, replace: tuple[str, str, str] | None = None) -> Path:
    """Copies the sources into `work` and returns the built checker.

    `replace` is (file of core/geometry, text, new text), for planting an error. The
    text must occur exactly once."""
    for name, source in MEMBERS:
        copy_package(source, work / name)
    if replace:
        name, old, new = replace
        planted = work / "geometry" / name
        source = planted.read_text()
        if source.count(old) != 1:
            sys.exit(f"{name}: expected once, found {source.count(old)} times: {old}")
        planted.write_text(source.replace(old, new))
    members = ", ".join(f'"{name}"' for name, _ in MEMBERS)
    (work / "workspace.blood").write_text(f"Workspace {{ members: [{members}] }}\n")
    out = work / "g3dcheck"
    blood_build(work, ["--lto", "thin", "g3dcheck.main", "-o", str(out)])
    return out


def run(checker: Path, arguments: list[str], **options) -> subprocess.CompletedProcess:
    return subprocess.run([str(checker), *arguments], stdin=subprocess.DEVNULL, **options)


def count_in_turn(checker: Path, reference: Path, vectors: list[str], rounds: int,
                  what: str) -> None:
    """Counts the commands of `vectors` in the reference engine and in ours alternately,
    so that a change in load reaches both. Instructions repeat from run to run. The lowest
    cycle count of the rounds is the one least disturbed. `what` heads the table."""
    captured = {"capture_output": True, "text": True, "check": True}
    totals: dict[str, dict[str, int]] = {}
    for _ in range(rounds):
        for name, done in (
            ("reference", subprocess.run([str(reference), "bench", "--repeat", "1", *vectors],
                                         stdin=subprocess.DEVNULL, **captured)),
            ("geometry", run(checker, ["--bench", "1", *vectors], **captured)),
        ):
            words = done.stdout.split()
            now = {words[i]: int(words[i + 1]) for i in range(0, len(words), 2)}
            if name in totals:
                now["cycles"] = min(now["cycles"], totals[name]["cycles"])
            totals[name] = now
    frames = totals["geometry"]["vblanks"]
    commands = totals["geometry"]["commands"]
    print(f"{what}: {commands} commands, {frames} VBlanks, cycles lowest of {rounds}")
    print(f"{'':10} {'instructions':>27} {'cycles':>25}")
    print(f"{'':10} {'a command':>13} {'a VBlank':>13} {'a command':>12} {'a VBlank':>12}")
    for name, t in totals.items():
        print(f"{name:10} {t['instructions'] / commands:13.1f} {t['instructions'] // frames:13} "
              f"{t['cycles'] / commands:12.1f} {t['cycles'] // frames:12}")
    ours, theirs = totals["geometry"], totals["reference"]
    print(f"ratio      {ours['instructions'] / theirs['instructions']:13.2f} {'':13} "
          f"{ours['cycles'] / theirs['cycles']:12.2f}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the build")
    parser.add_argument("--bench", type=int, metavar="ROUNDS", help="count instead of compare")
    parser.add_argument("--reference", type=Path, metavar="G3DVEC",
                        help="with --bench: the built vector tool, which counts the reference")
    parser.add_argument("vectors", nargs="+", help="vector files")
    args = parser.parse_args()
    if bool(args.reference) != bool(args.bench):
        parser.error("--bench ROUNDS and --reference G3DVEC go together")
    checker = build(args.work.resolve())
    if args.bench:
        count_in_turn(checker, args.reference.resolve(), args.vectors, args.bench, "commands")
        return 0
    return run(checker, args.vectors).returncode


if __name__ == "__main__":
    sys.exit(main())
