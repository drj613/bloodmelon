#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Puts one error at a time into a copy of the I/O units and checks that the vector
file catches it. Exit status 1 if one goes unnoticed."""

import argparse
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True  # keep __pycache__ out of the source tree
import run

# name: (file, text, replacement)
PLANTS = {
    "the ARM7 has no 32-bit write of RCNT": (
        "io7.blood",
        "        0x0400_0134u32 => sys.guest.io7.rcnt = val & 0xFFFFu32,\n",
        ""),
    "an empty queue reads as zero": (
        "ipc.blood",
        "        sys.guest.ipc.control[own] |= 0x4000u32\n        return val\n",
        "        sys.guest.ipc.control[own] |= 0x4000u32\n        return 0u32\n"),
    "send-done looks at the receiver's enable": (
        "ipc.blood",
        "(sys.guest.ipc.control[other] & 0x0004u32)",
        "(sys.guest.ipc.control[own] & 0x0004u32)"),
    "INT_MIN / -1 gives a sign-extended quotient": (
        "mathunit.blood",
        "sys.guest.math.result = 0x8000_0000u64\n",
        "sys.guest.math.result = 0xFFFF_FFFF_8000_0000u64\n"),
    "the square root does not overflow": (
        "mathunit.blood",
        "        let prod: u32 = (res << 1u32) + 1u32\n"
        "        if rem >= prod.to_u64() {\n"
        "            rem -= prod.to_u64()\n",
        "        let prod: u64 = (res.to_u64() << 1u32) + 1u64\n"
        "        if rem >= prod {\n"
        "            rem -= prod\n"),
    "KEYCNT bit 15 means any key": (
        "keys.blood",
        "let every: bool = (control & 0x8000u32) != 0u32",
        "let every: bool = false"),
    "a 32-bit write leaves WRAMCNT alone": (
        "io9.blood",
        "            map_swram(mut sys, val >> 24u32)\n",
        ""),
    "the ARM7 does not see EXMEMCNT bit 7": (
        "io9.blood",
        "(new & 0xFF80u32) | (sys.guest.exmemcnt1 & 0x007Fu32)",
        "(new & 0xFF00u32) | (sys.guest.exmemcnt1 & 0x00FFu32)"),
    # what the constructed file has to hold for each of these is named in src/main.cpp
    "an unknown access is logged without its details": (
        "io9.blood",
        "sys.host.unknown.accesses.push(UnknownAccess { cpu, write, width, addr, value })",
        "sys.host.unknown.accesses.push(UnknownAccess {})"),
    "reads past 0x04004020 are reported": (
        "io9.blood",
        "(addr & 0xFFFF_F000u32) != 0x0400_4000u32",
        "(addr & 0xFFFF_FFE0u32) != 0x0400_4000u32"),
    "HALTCNT stops without its reason": (
        "io7.blood",
        "0x40u32 => stop_run(mut sys, ERROR_GBA_MODE),",
        "0x40u32 => stop_run(mut sys, 0u32),"),
    "a 16-bit write skips the second VRAM bank": (
        "io9.blood",
        "            vram_cnt_write(mut sys, bank + 1u32, v >> 8u32)\n",
        ""),
    "a byte goes to SPI twice": (
        "io7.blood",
        "0x0400_01C2u32 => spi_write(mut sys, mut ar, 8u32, addr, v),",
        "0x0400_01C2u32 => {\n            spi_write(mut sys, mut ar, 8u32, addr, v)\n"
        "            spi_write(mut sys, mut ar, 8u32, addr, v)\n        },"),
    "a debug command is judged by its last byte": (
        "io9.blood",
        "let tail: bool = name[4u64] == 0x63u8 && name[5u64] == 0x6Cu8 && name[6u64] == 0x6Bu8 &&\n"
        "                         name[7u64]",
        "let tail: bool = name[7u64]"),
    "a debug string's address does not wrap": (
        "io9.blood",
        "@overflow(wrap)\nfn print_formatted(",
        "fn print_formatted("),
    "the ARM7's sound registers are mirrored": (
        "io7.blood",
        "{ addr >= 0x0400_0400u32 && addr < 0x0400_0520u32 }",
        "{ (addr & 0xFF00_FFFFu32) >= 0x0400_0400u32 && (addr & 0xFF00_FFFFu32) < 0x0400_0520u32 }"),
    "the pen's bit is upside down": (
        "keys.blood",
        "    if down {\n",
        "    if !down {\n"),
    "the clock is read one byte wide": (
        "io7.blood",
        "0x0400_0138u32 => rtc_read(sys, 16u32, addr),",
        "0x0400_0138u32 => rtc_read(sys, 8u32, addr),"),
    "a key change lifts the pen": (
        "keys.blood",
        "(old & 0xFFFC_FC00u32) |",
        "(old & 0xFFBC_FC00u32) | 0x0040_0000u32 |"),
    "a write of EXMEMCNT sets bits 13 and 14": (
        "io9.blood",
        "let new: u32 = (old & 0x6000u32) | (val & 0x88FFu32)",
        "let new: u32 = 0x6000u32 | (val & 0x88FFu32)"),
    "a write of IPCSYNC drops the bits nothing uses": (
        "ipc.blood",
        "(sys.guest.ipc.sync[own] & 0xB0FFu32)",
        "(sys.guest.ipc.sync[own] & 0x000Fu32)"),
}


def plant(name: str, work: Path, table: Path, vectors: Path) -> str:
    """Returns the first difference the checker reports, or an empty string."""

    def edit(package: Path) -> None:
        file, text, replacement = PLANTS[name]
        source = (package / file).read_text()
        if source.count(text) != 1:
            raise SystemExit(f"{name}: the text to replace is in {file} {source.count(text)} times")
        (package / file).write_text(source.replace(text, replacement))

    checker = run.build(work, edit)
    result = subprocess.run([str(checker), str(table), str(vectors)], stdin=subprocess.DEVNULL,
                            capture_output=True, text=True)
    if result.returncode == 0:
        return ""
    if "blood trap" in result.stderr:
        return result.stderr[result.stderr.index("blood trap"):].splitlines()[0]
    if result.returncode != 1:
        raise SystemExit(f"{name}: the checker stopped with status {result.returncode}\n{result.stderr}")
    return next(line for line in result.stdout.splitlines() if line.startswith("  record ")).strip()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the builds")
    parser.add_argument("--melonds", type=Path, required=True, help="the reference's source tree")
    parser.add_argument("vectors", type=Path)
    args = parser.parse_args()
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    table = work / "registers.bin"
    table.write_bytes(run.register_table(args.melonds.resolve()))
    missed = 0
    for name in PLANTS:
        found = plant(name, work, table, args.vectors.resolve())
        print(f"{'caught' if found else 'MISSED'}  {name}: {found}", flush=True)
        missed += not found
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
