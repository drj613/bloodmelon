#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the checker of the cartridge slot in a scratch directory and runs it.

The checker is one package with the slot's files of core/nds, so both are copied into
the work directory.
"""

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
CORE = HERE.parent.parent / "core" / "nds"


def sources() -> list[Path]:
    slot = sorted(f for f in CORE.glob("cart_*.blood") if f.name != "cart_tests.blood")
    return slot + sorted((HERE / "check").glob("?*.blood"))


def blood_build(files: list[Path], package: Path, arguments: list[str]) -> None:
    """Copies `files` into `package` and builds it."""
    package.mkdir(parents=True, exist_ok=True)
    # "?" leaves out the ".blood" cache directory, which the pattern would match
    for stale in package.glob("?*.blood"):
        stale.unlink()
    for file in files:
        shutil.copy(file, package / file.name)
    subprocess.run(["blood", "build", "--release", *arguments], cwd=package,
                   stdin=subprocess.DEVNULL, check=True)


def build(work: Path, replace: tuple[str, str, str] | None = None) -> Path:
    """Returns the built checker.

    `replace` is (file name, text, new text), for planting an error. The text must occur
    exactly once."""
    files = sources()
    if replace:
        name, old, new = replace
        planted = work / "planted" / name
        original = next(f for f in files if f.name == name)
        text = original.read_text()
        if text.count(old) != 1:
            sys.exit(f"{name}: expected once, found {text.count(old)} times: {old}")
        planted.parent.mkdir(parents=True, exist_ok=True)
        planted.write_text(text.replace(old, new))
        files[files.index(original)] = planted
    out = work / "cartcheck"
    blood_build(files, work / "package", ["--lto", "thin", "nds.main", "-o", str(out)])
    return out


def case_directories(vectors: Path) -> list[str]:
    return sorted(str(d) for d in vectors.iterdir() if (d / "stream.bin").is_file())


def run(checker: Path, arguments: list[str], **options) -> subprocess.CompletedProcess:
    return subprocess.run([str(checker), *arguments], stdin=subprocess.DEVNULL, **options)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the build")
    parser.add_argument("arguments", nargs=argparse.REMAINDER,
                        help="what the checker takes; see README.md")
    args = parser.parse_args()
    return run(build(args.work.resolve()), args.arguments).returncode


if __name__ == "__main__":
    sys.exit(main())
