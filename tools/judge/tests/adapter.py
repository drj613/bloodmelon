#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the three frame-based judge commands on a ROM or a loaded state."""
import argparse
import filecmp
import subprocess
import tempfile
from pathlib import Path


def run(program, args):
    return subprocess.run([program, *args], stdin=subprocess.DEVNULL, capture_output=True, timeout=120)


def check(a, work):
    starts = ["--rom", a.rom]
    if a.save:
        starts += ["--save", a.save]
    if a.state:
        starts += ["--state", a.state]
    failures = []

    def compare(name, cmd, args, status=0, files=None):
        pair = []
        for program, extra, side in [(a.ref, [], "ref"), (a.core, ["--bios", a.bios], "core")]:
            dest = work / name / side
            dest.mkdir(parents=True)
            argv = [cmd, *starts, *extra, *args]
            if files:
                argv.extend([files, dest if files == "--dir" else dest / "events.tsv"])
            result = run(program, argv)
            if result.returncode != status:
                print(name, side, "exit", result.returncode, "expected", status, result.stderr[:120])
                failures.append(name)
            pair.append((result.stdout, dest))
        (raw, d), (other, e) = pair
        if raw != other:
            print(name, "stdout differs", len(raw), len(other))
            failures.append(name)
        if files:
            names = {p.name for p in d.iterdir()} | {p.name for p in e.iterdir()}
            if not names:
                raise RuntimeError(f"{name} wrote no files")
            for n in sorted(names):
                if not (d / n).is_file() or not (e / n).is_file() or not filecmp.cmp(d / n, e / n, shallow=False):
                    failures.append(name)
                    print(name, "difference in", n)
        if name not in failures:
            print("ok", name)

    for group in ("none", "none,fb", "all", "all,state,events,insns", "fb,audio,insns"):
        compare(group, "run", ["--frames", "2", "--hash", group])
    inputs = work / "held.txt"
    inputs.write_text("+0 +03777 touch +0x80 0x60\n1 0xfff\n9223372036854775807 +0xFFF\n")
    compare("input", "run", ["--frames", "2", "--hash", "cpu,io", "--input", inputs])
    for frame in ("0", "2"):
        compare("at-" + frame, "dumpstate", ["--at", frame], files="--dir")
    args = ["--from", "1", "--to", "2", "--unit", "frame"]
    compare("trace", "trace", ["--frames", "2", *args], files="--events")
    compare("unfinished", "trace", ["--frames", "1", *args], status=3, files="--events")
    compare("partial", "trace", ["--frames", "1", "--from", "0", "--to", "2", "--unit", "frame"],
            status=3, files="--events")
    if run(a.core, ["trace", "--bios", a.bios, *starts, "--frames", "1", "--from", "0", "--to", "1"]).returncode != 2:
        failures.append("missing-unit")
    for name, line in [("frame-overflow", "9223372036854775808 0xfff"), ("bad-mask", "0 ++1")]:
        inputs.write_text(line + "\n")
        compare(name, "run", ["--frames", "2", "--hash", "cpu", "--input", inputs], status=1)
    if failures:
        print("failed", ", ".join(sorted(set(failures))))
        return 1
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("ref", "core", "bios", "rom", "state", "save"):
        p.add_argument("--" + name, required=name not in ("state", "save"))
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        return check(args, Path(tmp))


if __name__ == "__main__":
    raise SystemExit(main())
