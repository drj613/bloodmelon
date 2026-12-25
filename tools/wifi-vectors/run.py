#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the checker of the Wi-Fi unit in a scratch directory and runs it on
vector files."""

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
CORE = HERE.parent.parent / "core" / "nds"
LIMIT = 300     # seconds; a pass over every vector file takes seconds


def build(work: Path, unit: Path = CORE, edit=None) -> Path:
    """Copies the checker, the unit's files and the savestate codec they walk into
    one package in `work` and returns the built checker. `edit` may change the
    copies before the build."""
    package = work / "package"
    package.mkdir(parents=True, exist_ok=True)
    for stale in package.glob("*.blood"):
        if stale.is_file():          # the compiler keeps a .blood directory here
            stale.unlink()
    sources = sorted(f for f in unit.glob("wifi*.blood") if not f.name.endswith("_tests.blood"))
    if not sources:
        sys.exit(f"run.py: no wifi*.blood in {unit}")
    for file in sources + [CORE / "codec.blood"] + sorted((HERE / "check").glob("*.blood")):
        shutil.copy(file, package / file.name)
    if edit:
        edit(package)
    out = work / "wificheck"
    out.unlink(missing_ok=True)
    subprocess.run(["blood", "build", "--release", "--lto", "thin", "nds.main", "-o", str(out)],
                   cwd=package, stdin=subprocess.DEVNULL, check=True)
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the build")
    parser.add_argument("--unit", type=Path, default=CORE, help="directory of wifi*.blood")
    parser.add_argument("vectors", nargs="+", type=Path, help="vector files")
    args = parser.parse_args()
    checker = build(args.work.resolve(), args.unit.resolve())
    command = [str(checker)] + [str(path.resolve()) for path in args.vectors]
    try:
        return subprocess.run(command, stdin=subprocess.DEVNULL, timeout=LIMIT).returncode
    except subprocess.TimeoutExpired:
        sys.exit(f"run.py: the checker did not end within {LIMIT} s; "
                 "the last case it names is the one it does not leave")


if __name__ == "__main__":
    sys.exit(main())
