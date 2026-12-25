#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plants one error at a time in the units and requires the vectors to catch
each.

  plant.py --work DIR VECTORS...
"""

import argparse
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True

from run import CORE, build

# (what, file, text, the wrong text)
ERRORS = [
    ("SPI delay of the two slow rates", "spi_bus.blood",
     "64u32 << (cnt & 3u16).to_u32()", "64u32 << (cnt & 1u16).to_u32()"),
    ("turning the bus off releases the new device", "spi_bus.blood",
     "spi_release(mut sys, spi_selected(cnt)) }", "spi_release(mut sys, spi_selected(val)) }"),
    ("user settings checksum starts at 0", "firmware.blood",
     "set16(sys, mut ar, at + U_CHECKSUM, image_crc16(sys, ar, at, 0x70, 0xFFFF))",
     "set16(sys, mut ar, at + U_CHECKSUM, image_crc16(sys, ar, at, 0x70, 0))"),
    ("flash write wraps within a page", "spi_flash.blood",
     "sys.guest.spi.flash.data = val\n            sys.guest.spi.flash.addr += 1u32",
     "sys.guest.spi.flash.data = val\n            sys.guest.spi.flash.addr = "
     "(sys.guest.spi.flash.addr & ~0xFFu32) | ((sys.guest.spi.flash.addr.wrapping_add(1u32)) & 0xFFu32)"),
    ("touch x scaled by 8", "spi_touch.blood",
     "sys.guest.spi.touch.x = x << 4u16", "sys.guest.spi.touch.x = x << 3u16"),
    ("leap year from the BCD digits", "rtc_calendar.blood",
     "(from_bcd(sys.guest.rtc.date_time[0]) & 3u8) == 0u8", "(sys.guest.rtc.date_time[0] & 3u8) == 0u8"),
    ("alarm minute compared in six bits", "rtc_calendar.blood",
     "(alarm[2] & 0x7Fu8) == sys.guest.rtc.date_time[5]", "(alarm[2] & 0x3Fu8) == sys.guest.rtc.date_time[5]"),
    ("12 hour mode never leaves PM", "rtc_calendar.blood",
     "pm ^= HOUR_PM", "pm |= HOUR_PM"),
]


def plant(number: int, work: Path, unit: Path, vectors: list[str]) -> bool:
    """Builds the units with one error and says whether the vectors catch it."""
    what, name, old, new = ERRORS[number]

    def edit(package: Path) -> None:
        path = package / name
        text = path.read_text()
        if text.count(old) != 1:
            sys.exit(f"plant.py: '{what}': {name} holds the text {text.count(old)} times, expected once: {old!r}")
        path.write_text(text.replace(old, new))

    checker = build(work / f"plant{number}", unit, edit)
    result = subprocess.run([str(checker), "vectors", *vectors], stdin=subprocess.DEVNULL,
                            capture_output=True, text=True)
    lines = result.stdout.strip().splitlines() or ["no output"]
    # a trap is no catch: require a counted difference
    if result.returncode == 1 and lines[-1].endswith(" differ"):
        print(f"caught  {what}: {lines[-1]}\n        first: {lines[0].strip()}", flush=True)
        return True
    print(f"MISSED  {what}: exit {result.returncode}: {lines[-1]}", flush=True)
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the builds")
    parser.add_argument("--unit", type=Path, default=CORE, help="directory of the units' files")
    parser.add_argument("vectors", nargs="+", type=Path, help="vector files")
    args = parser.parse_args()
    work = args.work.resolve()
    vectors = [str(path.resolve()) for path in args.vectors]
    caught = [plant(number, work, args.unit.resolve(), vectors) for number in range(len(ERRORS))]
    print(f"{sum(caught)} of {len(ERRORS)} caught")
    return 0 if all(caught) else 1


if __name__ == "__main__":
    sys.exit(main())
