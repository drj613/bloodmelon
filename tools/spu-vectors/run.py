#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the checker of the sound unit in a scratch directory and runs it."""

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
CORE = HERE.parent.parent / "core" / "nds"


def build(work: Path, unit: Path = CORE, edit=None) -> Path:
    """Copies the checker and the unit's files into one package in `work` and
    returns the built checker. `edit` may change the copies before the build."""
    package = work / "package"
    package.mkdir(parents=True, exist_ok=True)
    for stale in package.glob("*.blood"):
        if stale.is_file():          # the compiler keeps a .blood directory here
            stale.unlink()
    sources = sorted(unit.glob("spu*.blood"))
    if not sources:
        sys.exit(f"run.py: no spu*.blood in {unit}")
    for file in sources + sorted((HERE / "check").glob("*.blood")):
        shutil.copy(file, package / file.name)
    if edit:
        edit(package)
    out = work / "spucheck"
    subprocess.run(["blood", "build", "--release", "--lto", "thin", "nds.main", "-o", str(out)],
                   cwd=package, stdin=subprocess.DEVNULL, check=True)
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the build")
    parser.add_argument("--unit", type=Path, default=CORE, help="directory of spu*.blood")
    parser.add_argument("--silent", action="store_true", help="audio output off")
    parser.add_argument("--bench", action="store_true", help="count instead of compare")
    parser.add_argument("vectors", nargs="+", type=Path, help="vector files")
    args = parser.parse_args()
    checker = build(args.work.resolve(), args.unit.resolve())
    command = [str(checker)]
    command += ["--bench"] if args.bench else []
    command += ["--silent"] if args.silent else []
    command += [str(path.resolve()) for path in args.vectors]
    return subprocess.run(command, stdin=subprocess.DEVNULL).returncode


if __name__ == "__main__":
    sys.exit(main())
