#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the checker of the I/O units in a scratch directory and runs it on streams.

The checker is the five files of the units, the arena and the bus timings of
core/nds, and check/, which stands in for the rest of the console. The table of which
other unit holds each register is read from the reference's NDS.cpp.
"""

import argparse
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
NDS = HERE.parent.parent / "core" / "nds"

UNIT_FILES = ("ipc.blood", "mathunit.blood", "keys.blood", "io9.blood", "io7.blood",
              "arena.blood", "timing.blood")
LEAVES = ("geometry", "render2d", "render3d")      # what the core's manifest names

# cpu, width, address: registers a game polls, as `iovec bench` lists them
BENCHED = (
    (0, 16, 0x04000180), (1, 16, 0x04000180),   # IPCSYNC
    (0, 16, 0x04000184), (1, 16, 0x04000184),   # IPCFIFOCNT
    (0, 16, 0x04000006), (1, 16, 0x04000006),   # VCOUNT
    (0, 32, 0x04000214), (1, 32, 0x04000214),   # IF
    (0, 16, 0x04000130),                        # KEYINPUT
    (0, 16, 0x04000280),                        # DIVCNT
    (0, 32, 0x040002A0),                        # DIV_RESULT
)

# the bits of check/units.blood, by what the reference's text calls; the interrupt
# registers come first, because their names hold those of the units that raise them
UNITS = (
    (1024, ("IF[", "IE[", "IME")),
    (2, ("GPU2D_A", "GPU2D_B")),
    (4, ("GPU3D",)),
    (1, ("GPU.Read", "GPU.Write", "SetDispStat", "SetVCount", "DispStat", "VCount")),
    (8, ("MapVRAM", "VRAMCNT", "VRAMSTAT")),
    (16, ("DMAs[",)),
    (32, ("TimerGetCounter", "TimerStart", "Timers[")),
    (64, ("NDSCartSlots",)),
    (128, ("SPI.",)),
    (256, ("RTC.",)),
    (512, ("SPU.Read", "SPU.Write")),
)

LABEL = re.compile(r"\bcase\s+(0x[0-9A-Fa-f]+)\s*:|CASE_READ8_(16|32)BIT\((0x[0-9A-Fa-f]+),\s*([^\n]*)\)")
# `if (A <= addr && addr < B)`, or that in parentheses with one more address
RANGE = re.compile(r"if\s*\(\s*(\()?addr >= (0x[0-9A-Fa-f]+) && addr < (0x[0-9A-Fa-f]+)"
                   r"(?(1)\)(?:\s*\|\|\s*\(addr == (0x[0-9A-Fa-f]+)\))?)\s*\)\s*\{(.*?)\}", re.S)


def units_of(text: str) -> int:
    """The other units a case of the reference uses."""
    for bit, words in UNITS:
        if any(word in text for word in words):
            return bit
    return 0


def body(source: str, signature: str) -> str:
    start = source.index(signature)
    return source[start:source.index("\n}\n", start)]


def switch_of(function: str) -> tuple[str, str]:
    """The text inside the switch and the text after it."""
    open_at = function.index("{", function.index("switch"))
    depth = 0
    for at in range(open_at, len(function)):
        if function[at] == "{":
            depth += 1
        elif function[at] == "}":
            depth -= 1
            if depth == 0:
                return function[open_at + 1:at], function[at + 1:]
    raise ValueError("switch without an end")


def register_table(melonds: Path) -> bytes:
    source = re.sub(r"//[^\n]*", "", (melonds / "src" / "NDS.cpp").read_text())
    table = bytearray()
    for cpu, arm in enumerate(("ARM9", "ARM7")):
        for write, way in enumerate(("Read", "Write")):
            for width in (8, 16, 32):
                kind = "void" if write else f"u{width}"
                function = body(source, f"\n{kind} NDS::{arm}IO{way}{width}(")
                switch, rest = switch_of(function)
                key = cpu | write << 8 | width << 16
                pending = []
                labels = list(LABEL.finditer(switch))
                for i, label in enumerate(labels):
                    end = labels[i + 1].start() if i + 1 < len(labels) else len(switch)
                    if label[2]:
                        first = int(label[3], 16)
                        table += struct.pack("<4I", key, first, first + int(label[2]) // 8 - 1,
                                             units_of(label[4]))
                        continue
                    pending.append(int(label[1], 16))
                    text = switch[label.end():end]
                    if text.strip():
                        for address in pending:
                            table += struct.pack("<4I", key, address, address, units_of(text))
                        pending = []
                for found in RANGE.finditer(rest):
                    mask = units_of(found[5])
                    table += struct.pack("<4I", key, int(found[2], 16), int(found[3], 16) - 1, mask)
                    if found[4]:
                        table += struct.pack("<4I", key, int(found[4], 16), int(found[4], 16), mask)
    # MASTER_BRIGHT goes through `GPU.Read` and `GPU.Write` to the 2D engines
    for at in range(0, len(table), 16):
        key, first, last, mask = struct.unpack_from("<4I", table, at)
        if key & 1 == 0 and mask == 1 and first in (0x0400006C, 0x0400006D, 0x0400106C, 0x0400106D):
            struct.pack_into("<I", table, at + 12, 2)
    return bytes(table)


def build(work: Path, edit=None, bench: bool = False) -> Path:
    """Copies the sources into `work` and returns the built checker, or with `bench` the
    program that counts instructions. `edit` may change the copies before the build."""
    package = work / "nds"
    package.mkdir(parents=True, exist_ok=True)
    for stale in package.glob("*.blood"):
        if stale.is_file():
            stale.unlink()
    check = HERE / "check"
    files = [NDS / name for name in UNIT_FILES]
    if bench:
        files += [NDS / "perf.blood", check / "bench.blood", check / "sys.blood"]
    else:
        files += [file for file in check.glob("*.blood") if file.name != "bench.blood"]
    for file in files:
        shutil.copy(file, package / file.name)
    shutil.copy(NDS / "package.blood", package)
    for leaf in LEAVES:
        (work / leaf).mkdir(exist_ok=True)
        for file in (NDS.parent / leaf).glob("*.blood"):
            if file.is_file():
                shutil.copy(file, work / leaf)
    if edit:
        edit(package)
    members = ", ".join(f'"{name}"' for name in ("nds", *LEAVES))
    (work / "workspace.blood").write_text(f"Workspace {{ members: [{members}] }}\n")
    out = work / ("iobench" if bench else "iocheck")
    # instructions are counted as the core is built; the checker builds in half the time
    # without LTO, once for each planted error
    lto = ["--lto", "thin"] if bench else []
    subprocess.run(["blood", "build", "--release", *lto, "nds.main", "-o", str(out)],
                   cwd=work, stdin=subprocess.DEVNULL, check=True)
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the build")
    parser.add_argument("--melonds", type=Path, required=True, help="the reference's source tree")
    parser.add_argument("--state", type=Path, help="the console a recorded stream starts from")
    parser.add_argument("--bench", action="store_true", help="count the instructions of register reads")
    parser.add_argument("streams", nargs="*", type=Path)
    args = parser.parse_args()
    work = args.work.resolve()
    if args.bench:
        bench = build(work, bench=True)
        registers = [str(n) for register in BENCHED for n in register]
        return subprocess.run([str(bench), *registers], stdin=subprocess.DEVNULL).returncode
    if not args.streams:
        parser.error("no stream")
    checker = build(work)
    table = work / "registers.bin"
    table.write_bytes(register_table(args.melonds.resolve()))
    command = [str(checker), str(table)]
    if args.state:
        command += ["--state", str(args.state.resolve())]
    return subprocess.run(command + [str(s.resolve()) for s in args.streams],
                          stdin=subprocess.DEVNULL).returncode


if __name__ == "__main__":
    sys.exit(main())
