#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plants one error at a time in a copy of the unit, builds the checker over it
and requires the vector files to catch it. Exits 1 when an error goes unseen."""

import argparse
import subprocess
import sys
from pathlib import Path

from run import CORE, LIMIT, build

# name, file, text, replacement
PLANTS = [
    ("compare interrupt", "wifi.blood",
     "            sys.guest.wifi.block_beacon_irq = false\n", ""),
    ("beacon count", "wifi.blood",
     "if source != BEACON_FORCED {", "if source == BEACON_BY_COUNT {"),
    ("receive filter", "wifi_rx.blood",
     "(control & 0x800) != 0 && (filter & 1) == 0", "(control & 0x800) != 0 && (filter & 2) == 0"),
    ("buffer wrap", "wifi_regs.blood",
     "if next >= end {", "if next > end {"),
    ("reply timing", "wifi_tx.blood",
     "(client_time.to_u32() + 10) * before", "(client_time.to_u32() + 8) * before"),
    ("client mask", "wifi_tx.blood",
     "addr + 12 + 24 + 2) & sys.guest.wifi.mp_client_fail", "addr + 12 + 24 + 2)"),
    ("acknowledgement", "wifi_tx.blood",
     "run_ahead.wrapping_sub(210)", "run_ahead.wrapping_sub(200)"),
    ("sequence number", "wifi_tx.blood",
     "W_TX_SLOT_CMD) & 0x4000) != 0)", "W_TX_SLOT_CMD) & 0x2000) != 0)"),
    ("rate", "wifi_tx.blood",
     "== 0x14 { 2u8 } else { 1u8 }", "!= 0x0A { 2u8 } else { 1u8 }"),
    ("power-off cleanup", "wifi.blood",
     "        wifi_or_reg(mut sys, W_POWER_STATE, 0x200)\n        sys.guest.wifi.us_until_power_on = 0\n",
     "        wifi_or_reg(mut sys, W_POWER_STATE, 0x200)\n"),
    ("frame asked on the wake tick", "wifi_link.blood",
     "&& sys.guest.wifi.com_status == 0\n", "&& sys.guest.wifi.com_status == 0 && !wifi_asleep(sys)\n"),
    ("replies asked on the wake tick", "wifi_link.blood",
     "&& sys.guest.wifi.mp_client_mask != 0 {",
     "&& sys.guest.wifi.mp_client_mask != 0 && !(wifi_asleep(sys) && sys.guest.wifi.com_status == 0) {"),
    ("asks for both", "wifi_link.blood",
     "ask |= WIFI_ASK_REPLIES", "ask = WIFI_ASK_REPLIES"),
    ("full buffer while sending", "wifi_rx.blood",
     "if sys.guest.wifi.tx_cur_slot == NO_SLOT {", "if true {"),
    ("overrun past the buffer", "wifi_rx.blood",
     "if at < 2048 { return sys.guest.wifi.rx_buffer[at] }\n",
     "if at < 2048 { return sys.guest.wifi.rx_buffer[at] }\n    if at >= 2048 { return 0 }\n"),
    ("beacon clock wrap", "wifi_rx.blood",
     "on_air.to_u64())\n}\n\n/// 8 micro", "on_air.to_i32().to_i64().to_u64())\n}\n\n/// 8 micro"),
    ("second association", "wifi_ap.blood",
     "|| sys.guest.wifi.ap.client != AP_AUTHENTICATED { return }", "|| sys.guest.wifi.ap.client == AP_IDLE { return }"),
]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the builds")
    parser.add_argument("--unit", type=Path, default=CORE, help="directory of wifi*.blood")
    parser.add_argument("--only", help="one planted error by name")
    parser.add_argument("vectors", nargs="+", type=Path, help="vector files, tried in order until one differs")
    args = parser.parse_args()
    missed = []
    for name, file, text, replacement in PLANTS:
        if args.only and name != args.only:
            continue

        def plant(package: Path) -> None:
            path = package / file
            source = path.read_text()
            if source.count(text) != 1:
                sys.exit(f"plant.py: {name}: {text!r} is {source.count(text)} times in {file}, not once")
            path.write_text(source.replace(text, replacement))

        checker = build(args.work.resolve(), args.unit.resolve(), plant)
        caught = None
        for vectors in args.vectors:
            try:
                result = subprocess.run([str(checker), str(vectors.resolve())], stdin=subprocess.DEVNULL,
                                        capture_output=True, text=True, errors="replace", timeout=LIMIT)
            except subprocess.TimeoutExpired:
                caught = f"no end within {LIMIT} s on {vectors.name}"
                break
            if result.returncode != 0:
                difference = next((l for l in result.stdout.splitlines() if "record at byte" in l), None)
                caught = difference.strip() if difference else f"exit {result.returncode}: {result.stderr.strip()[:200]}"
                break
        print(f"{name}: {'caught: ' + caught if caught else 'NOT CAUGHT'}", flush=True)
        if not caught:
            missed.append(name)
    print(f"{len(missed)} planted errors missed")
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
