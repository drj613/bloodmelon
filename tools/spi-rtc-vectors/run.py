#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the checker of the SPI bus and the clock in a scratch directory and
runs it.

  run.py --work DIR vectors FILE...
  run.py --work DIR stream STATE STREAM    (STATE may be gzipped)
  run.py --work DIR bench STATE STREAM
"""

import argparse
import gzip
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
CORE = HERE.parent.parent / "core" / "nds"
UNIT = ("spi_*.blood", "firmware*.blood", "rtc_*.blood", "mic.blood", "codec.blood")


def blood_build(package: Path, out: Path) -> None:
    subprocess.run(["blood", "build", "--release", "--lto", "thin", "nds.main", "-o", str(out)],
                   cwd=package, stdin=subprocess.DEVNULL, check=True)


def build(work: Path, unit: Path = CORE, edit=None) -> Path:
    """Copies the checker and the units' files into one package in `work` and
    returns the built checker. `edit` may change the copies before the build."""
    package = work / "package"
    package.mkdir(parents=True, exist_ok=True)
    for stale in package.glob("*.blood"):
        if stale.is_file():          # the compiler keeps a .blood directory here
            stale.unlink()
    sources = sorted(file for pattern in UNIT for file in unit.glob(pattern))
    if not sources:
        sys.exit(f"run.py: no {', '.join(UNIT)} in {unit}")
    for file in sources + sorted((HERE / "check").glob("*.blood")):
        shutil.copy(file, package / file.name)
    if edit:
        edit(package)
    out = work / "spirtc"
    blood_build(package, out)
    return out


def plain_state(state: Path, work: Path) -> Path:
    """The savestate at `state`, unpacked into `work` if it is gzipped."""
    with open(state, "rb") as f:
        if f.read(2) != b"\x1f\x8b":
            return state
    out = work / "state.mln"
    with gzip.open(state, "rb") as f, open(out, "wb") as g:
        shutil.copyfileobj(f, g)
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the build")
    parser.add_argument("--unit", type=Path, default=CORE, help="directory of the units' files")
    parser.add_argument("mode", choices=("vectors", "stream", "bench"))
    parser.add_argument("files", nargs="+", type=Path)
    args = parser.parse_args()
    work = args.work.resolve()
    files = [path.resolve() for path in args.files]
    checker = build(work, args.unit.resolve())
    if args.mode != "vectors":
        if len(files) != 2:
            parser.error(f"{args.mode} takes a savestate and a stream")
        files[0] = plain_state(files[0], work)
    command = [str(checker), args.mode] + [str(path) for path in files]
    return subprocess.run(command, stdin=subprocess.DEVNULL).returncode


if __name__ == "__main__":
    sys.exit(main())
