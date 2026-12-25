#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the checker of core/render2d in a scratch workspace and runs it.

A path dependency must lie in one workspace with its user, so the package and the
checker are copied side by side under the work directory.
"""

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
RENDER2D = HERE.parent.parent / "core" / "render2d"


def build(work: Path, edit=None) -> Path:
    """Copies the sources into `work` and returns the built checker. `edit` may
    change the copies before the build."""
    for name, source in (("render2d", RENDER2D), ("check", HERE / "check")):
        target = work / name
        target.mkdir(parents=True, exist_ok=True)
        for stale in target.glob("*.blood"):
            stale.unlink()
        for file in source.glob("*.blood"):
            shutil.copy(file, target / file.name)
    if edit:
        edit(work)
    (work / "workspace.blood").write_text('Workspace { members: ["render2d", "check"] }\n')
    out = work / "r2dcheck"
    env = dict(os.environ, BLOOD_QUERY_V2_COLD="1")
    subprocess.run(["blood", "build", "--release", "--lto", "thin", "r2dcheck.main", "-o", str(out)],
                   cwd=work, env=env, stdin=subprocess.DEVNULL, check=True)
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the build")
    parser.add_argument("--bench", type=int, metavar="ROUNDS", help="count instead of compare")
    parser.add_argument("vectors", nargs="+", help="vector files")
    args = parser.parse_args()
    checker = build(args.work.resolve())
    command = [str(checker)]
    if args.bench:
        command += ["--bench", str(args.bench)]
    return subprocess.run(command + args.vectors, stdin=subprocess.DEVNULL).returncode


if __name__ == "__main__":
    sys.exit(main())
