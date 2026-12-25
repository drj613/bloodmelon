#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the checker of core/nds/vram*.blood in a scratch workspace and runs it.

The checker is compiled as part of the core's namespace from `arena.blood`,
`vram*.blood` and `check/main.blood`, with render2d for the capture unit and render3d
for the texture view the arena holds.
"""

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
CORE = HERE.parent.parent / "core"


def build(work: Path, edit=None) -> Path:
    """Copies the sources into `work` and returns the built checker. `edit` may
    change the copies before the build."""
    sources = {
        "check": [CORE / "nds" / "arena.blood", *sorted((CORE / "nds").glob("vram*.blood")),
                  HERE / "check" / "main.blood", HERE / "check" / "package.blood"],
        "render2d": sorted((CORE / "render2d").glob("*.blood")),
        "render3d": sorted((CORE / "render3d").glob("*.blood")),
    }
    for name, files in sources.items():
        target = work / name
        target.mkdir(parents=True, exist_ok=True)
        for stale in target.glob("*.blood"):
            stale.unlink()
        for file in files:
            shutil.copy(file, target / file.name)
    if edit:
        edit(work)
    members = 'Workspace { members: ["render2d", "render3d", "check"] }\n'
    (work / "workspace.blood").write_text(members)
    out = work / "vramcheck"
    out.unlink(missing_ok=True)
    subprocess.run(["blood", "build", "--release", "--lto", "thin", "nds.main", "-o", str(out)],
                   cwd=work, stdin=subprocess.DEVNULL, check=True)
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the build")
    parser.add_argument("--bench", action="store_true", help="count instead of compare")
    parser.add_argument("vectors", type=Path, nargs="+", help="vector files")
    args = parser.parse_args()
    vectors = [str(v.resolve()) for v in args.vectors]
    checker = build(args.work.resolve())
    command = [str(checker)]
    if args.bench:
        command.append("--bench")
    return subprocess.run(command + vectors, stdin=subprocess.DEVNULL).returncode


if __name__ == "__main__":
    sys.exit(main())
