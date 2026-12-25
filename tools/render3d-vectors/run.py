#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the checker of core/render3d in a scratch workspace and runs it.

A path dependency must lie in one workspace with its user, so the package and the
checker are copied side by side under the work directory.
"""

import argparse
import os
import resource
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
RENDER3D = HERE.parent.parent / "core" / "render3d"


def build(work: Path, replace: tuple[str, str, str] | None = None) -> Path:
    """Copies the sources into `work` and returns the built checker.

    `replace` is (file of core/render3d, text, new text), for planting an error. The
    text must occur exactly once."""
    for name, source in (("render3d", RENDER3D), ("check", HERE / "check")):
        target = work / name
        target.mkdir(parents=True, exist_ok=True)
        for stale in target.glob("*.blood"):
            stale.unlink()
        for file in source.glob("*.blood"):
            shutil.copy(file, target / file.name)
    if replace:
        name, old, new = replace
        planted = work / "render3d" / name
        source = planted.read_text()
        if source.count(old) != 1:
            sys.exit(f"{name}: expected once, found {source.count(old)} times: {old}")
        planted.write_text(source.replace(old, new))
    (work / "workspace.blood").write_text('Workspace { members: ["render3d", "check"] }\n')
    out = work / "r3dcheck"
    env = dict(os.environ, BLOOD_QUERY_V2_COLD="1")
    command = ["blood", "build", "--release", "--lto", "thin", "r3dcheck.main", "-o", str(out)]
    subprocess.run(command, cwd=work, env=env, stdin=subprocess.DEVNULL, check=True)
    return out


def run(checker: Path, arguments: list[str], **options) -> subprocess.CompletedProcess:
    """Runs the checker with room on the stack: it builds its large values there before
    they move to the heap, which takes more than the usual 8 MiB."""
    def raise_stack_limit():
        hard = resource.getrlimit(resource.RLIMIT_STACK)[1]
        resource.setrlimit(resource.RLIMIT_STACK, (64 << 20, hard))

    return subprocess.run([str(checker), *arguments], stdin=subprocess.DEVNULL,
                          preexec_fn=raise_stack_limit, **options)


def count_in_turn(checker: Path, reference: Path, vectors: list[str], rounds: int) -> None:
    """Counts the reference renderer and the checker alternately, so that a change in load
    reaches both. Instructions repeat from run to run. The lowest cycle count of the rounds
    is the one least disturbed."""
    captured = {"capture_output": True, "text": True, "check": True}
    instructions: dict[str, int] = {}
    cycles: dict[str, int] = {}
    for _ in range(rounds):
        for name, done in (
            ("reference", subprocess.run([str(reference), "bench", *vectors],
                                         stdin=subprocess.DEVNULL, **captured)),
            ("render3d", run(checker, ["--bench", "1", *vectors], **captured)),
        ):
            # frames N instructions I cycles C, all per frame but the first
            words = done.stdout.strip().splitlines()[-1].split()
            instructions[name] = int(words[3])
            cycles[name] = min(int(words[5]), cycles.get(name, int(words[5])))
    print(f"per frame   instructions    cycles (lowest of {rounds})")
    for name in instructions:
        print(f"{name:10} {instructions[name]:13} {cycles[name]:9}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the build")
    parser.add_argument("--bench", type=int, metavar="ROUNDS", help="count instead of compare")
    parser.add_argument("--reference", type=Path, metavar="R3DVEC",
                        help="with --bench: count the reference renderer in turn with ours")
    parser.add_argument("vectors", nargs="+", help="vector files")
    args = parser.parse_args()
    if args.reference and not args.bench:
        parser.error("--reference counts, so it needs --bench ROUNDS")
    checker = build(args.work.resolve())
    if args.reference:
        count_in_turn(checker, args.reference.resolve(), args.vectors, args.bench)
        return 0
    bench = ["--bench", str(args.bench)] if args.bench else []
    return run(checker, bench + args.vectors).returncode


if __name__ == "__main__":
    sys.exit(main())
