#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Puts one error at a time into a copy of the sound unit and checks that the vector
files catch it. Exit status 1 if one goes unnoticed."""

import argparse
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True  # keep __pycache__ out of the source tree
import run

# name: file, text, replacement, then any further text and replacement pairs
PLANTS = {
    "ADPCM index": ("spu.blood",
        "if c.adpcm_index < 0 { c.adpcm_index = 0 } else if c.adpcm_index > 88 { c.adpcm_index = 88 }",
        "if c.adpcm_index < 0 { c.adpcm_index = 0 } else if c.adpcm_index > 87 { c.adpcm_index = 87 }"),
    "loop point": ("spu.blood",
        "if c.pos.to_u32() == c.loop_pos.wrapping_mul(2) {",
        "if c.pos.to_u32() == c.loop_pos.wrapping_mul(2).wrapping_add(1) {"),
    "PSG duty": ("spu.blood",
        "let high: bool = duty != 7 && (c.pos & 7).to_u32() >= 7 - duty",
        "let high: bool = (c.pos & 7).to_u32() >= 7 - duty"),
    "noise": ("spu.blood",
        "c.noise_val = (c.noise_val >> 1) ^ 0x6000",
        "c.noise_val = (c.noise_val >> 1) ^ 0x4000"),
    # The hardware adds channel 1 or 3 to a capture when bit 0 is set. The
    # reference does not.
    "capture add": ("spu.blood",
        "let sample: i32 = sound_clamp16((if u == 0 { left } else { right }) >> 8)",
        "let add: i32 = if (sys.guest.sound.capture[u].cnt & 1) == 0 { 0 } "
        "else if u == 0 { ch1 } else { ch3 }\n"
        "                let sample: i32 = sound_clamp16("
        "(if u == 0 { left } else { right }).wrapping_add(add) >> 8)"),
    "capture spill": ("spu.blood",
        "c.fifo_read_pos = (c.fifo_read_pos & keep) | (byte << shift)",
        "c.fifo_read_pos = c.fifo_read_pos"),
    "pan": ("spu.blood",
        "left = left.wrapping_add(sound_weigh(level, 128 - pan))",
        "left = left.wrapping_add(sound_weigh(level, 127 - pan))"),
    "FIFO refill timing": ("spu.blood",
        "c.cur_sample = c.fifo_take(2).to_u16().to_i16()\n    c.fifo_level <= 16",
        "c.cur_sample = c.fifo_take(2).to_u16().to_i16()\n    c.fifo_level < 16"),
    "bias": ("spu_output.blood",
        "(s.bias.to_i32() << 6) - 0x8000",
        "(s.bias.to_i32() << 6) - 0x7FC0"),
    "capture spill into capture 1": ("spu.blood",
        "else if u == 0 && index >= 11 { sys.guest.sound.capture[1].word(index - 11) }", ""),
    "capture control read": ("spu.blood",
        "0x0400_0508 => sys.guest.sound.capture[0].cnt,", "",
        "0x0400_0509 => sys.guest.sound.capture[1].cnt,", "",
        "0x0400_0508 => sound_capture_cnts(sys).to_u16(),", ""),
    "length high half": ("spu.blood",
        "(((words & 0x0000_FFFF) | (wide << 16)) & 0x001F_FFFF) << 2",
        "((words & 0x0000_FFFF) | (wide << 16)).wrapping_mul(4)"),
    "flush keeps the destination": ("spu.blood",
        "    for i in 0u32..4 {\n",
        "    let dst: u32 = sys.guest.sound.capture[u].dst_addr\n    for i in 0u32..4 {\n",
        "let at: u32 = sys.guest.sound.capture[u].dst_addr.wrapping_add(",
        "let at: u32 = dst.wrapping_add("),
    "flush keeps the length": ("spu.blood",
        "    for i in 0u32..4 {\n",
        "    let length: u32 = sys.guest.sound.capture[u].length\n    for i in 0u32..4 {\n",
        ">= sys.guest.sound.capture[u].length {\n            sys",
        ">= length {\n            sys"),
    "flush keeps the positions": ("spu.blood",
        "        sound_write_bus(mut sys, mut ar, at, word)\n",
        "        let next: u32 = sys.guest.sound.capture[u].fifo_read_pos.wrapping_add(1) & 3\n"
        "        let rest: u32 = sys.guest.sound.capture[u].fifo_level.wrapping_sub(4)\n"
        "        let to: u32 = sys.guest.sound.capture[u].fifo_write_offset.wrapping_add(4)\n"
        "        sound_write_bus(mut sys, mut ar, at, word)\n",
        "= sys.guest.sound.capture[u].fifo_read_pos.wrapping_add(1) & 3\n        sys",
        "= next\n        sys",
        "= sys.guest.sound.capture[u].fifo_level.wrapping_sub(4)\n        sys",
        "= rest\n        sys",
        "= sys.guest.sound.capture[u].fifo_write_offset.wrapping_add(4)\n        if",
        "= to\n        if"),
    "captures tested together": ("spu.blood",
        "        for u in 0u64..2 {\n            if (sys.guest.sound.capture[u].cnt & 0x80) != 0 {",
        "        let first: bool = (sys.guest.sound.capture[0].cnt & 0x80) != 0\n"
        "        let second: bool = (sys.guest.sound.capture[1].cnt & 0x80) != 0\n"
        "        for u in 0u64..2 {\n            if (u == 0 && first) || (u == 1 && second) {"),
    "capture size per sample": ("spu.blood",
        "    let size: u32 = if (sys.guest.sound.capture[u].cnt & 8) != 0 { 1u32 } else { 2u32 }\n"
        "    let value: u32 = if size == 1 { (sample >> 8).to_u32() & 0xFF } else { sample.to_u32() & 0xFFFF }\n",
        "",
        "        sys.guest.sound.capture[u].push(value, size)\n",
        "        let size: u32 = if (sys.guest.sound.capture[u].cnt & 8) != 0 { 1u32 } else { 2u32 }\n"
        "        let value: u32 = if size == 1 { (sample >> 8).to_u32() & 0xFF } "
        "else { sample.to_u32() & 0xFFFF }\n"
        "        sys.guest.sound.capture[u].push(value, size)\n"),
    "output pan before capture": ("spu.blood",
        "        for u in 0u64..2 {\n",
        "        let early1: i32 = sys.guest.sound.channel[1].pan.to_i32()\n"
        "        let early3: i32 = sys.guest.sound.channel[3].pan.to_i32()\n"
        "        for u in 0u64..2 {\n",
        "let pan1: i32 = sys.guest.sound.channel[1].pan.to_i32()", "let pan1: i32 = early1",
        "let pan3: i32 = sys.guest.sound.channel[3].pan.to_i32()", "let pan3: i32 = early3"),
    "mute before capture": ("spu.blood",
        "    let left_out: i32 = 0\n",
        "    let early: bool = sys.guest.sound.mute\n    let left_out: i32 = 0\n",
        "    sound_output(mut sys, cycles, left_out, right_out)\n",
        "    let late: bool = sys.guest.sound.mute\n"
        "    sys.guest.sound.mute = early\n"
        "    sound_output(mut sys, cycles, left_out, right_out)\n"
        "    sys.guest.sound.mute = late\n"),
    "manual mode stops at the end": ("spu.blood",
        "        } else if (cnt & (1u32 << 28)) != 0 {\n            return\n",
        "        } else {\n            return\n"),
    "read past the channel FIFO": ("spu.blood",
        "c.fifo[((byte_at >> 2) & 7).to_u64()] } else { at }",
        "c.fifo[((byte_at >> 2) & 7).to_u64()] } else { 31u32 }"),
    "mix interval": ("spu.blood",
        "sound_schedule(mut sys, true, interval, interval >> 1)",
        "sound_schedule(mut sys, true, 1024, 512)"),
    "short output buffer": ("spu_output.blood", " && frames * 2 + 1 < out.len()", ""),
    "previous samples at key-on": ("spu.blood",
        "    sys.guest.sound.channel[n].prev_sample = [0i16; 3]\n", ""),
    "last sample with output off": ("spu_output.blood",
        "    sys.guest.sound.output_last_samples = [l, r]\n    if !sys.host.audio.on { return }\n",
        "    if !sys.host.audio.on { return }\n    sys.guest.sound.output_last_samples = [l, r]\n"),
}

# run with audio output off, the only mode that notices them
SILENT = {"last sample with output off"}


def plant(name: str, work: Path, unit: Path, vectors: list) -> str:
    """Returns the first difference the checker reports, or an empty string."""
    file, *pairs = PLANTS[name]

    def edit(package: Path) -> None:
        target = package / file
        source = target.read_text()
        for text, replacement in zip(pairs[::2], pairs[1::2]):
            if source.count(text) != 1:
                sys.exit(f"plant '{name}': '{text}' must occur once in {file}; "
                         "update PLANTS in plants.py")
            source = source.replace(text, replacement)
        target.write_text(source)

    checker = run.build(work / name.replace(" ", "-"), unit, edit)
    mode = ["--silent"] if name in SILENT else []
    result = subprocess.run([str(checker), *mode, *vectors], stdin=subprocess.DEVNULL,
                            capture_output=True, text=True)
    if result.returncode == 0:
        return ""
    traps = [line for line in result.stderr.splitlines() if line.startswith("blood trap:")]
    if traps:
        return traps[0]
    if result.returncode != 1:
        sys.exit(f"plant '{name}': the checker failed with status {result.returncode}: "
                 f"{result.stderr.strip()}")
    # the checker names each file, then its differences under it
    lines = [line.strip() for line in result.stdout.splitlines() if ", after " in line]
    return lines[0] if lines else result.stdout.strip().splitlines()[-1]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the builds")
    parser.add_argument("--unit", type=Path, default=run.CORE, help="directory of spu*.blood")
    parser.add_argument("--jobs", type=int, default=1, help="plants built and run at once")
    parser.add_argument("vectors", nargs="+", type=Path, help="vector files")
    args = parser.parse_args()
    work, unit = args.work.resolve(), args.unit.resolve()
    vectors = [str(path.resolve()) for path in args.vectors]
    missed = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        found = pool.map(lambda name: plant(name, work, unit, vectors), PLANTS)
        for name, first in zip(PLANTS, found):
            print(f"{name}: {first or 'NOT CAUGHT'}", flush=True)
            missed += not first
    print(f"{len(PLANTS) - missed} of {len(PLANTS)} caught")
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
