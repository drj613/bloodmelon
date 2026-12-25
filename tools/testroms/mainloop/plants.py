#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plants one error at a time in a copy of core/, rebuilds core/nds, and lists the main loop
programs that catch it. See README.md.

    plants.py --ref REFCORE --work DIR [--jobs N] [NAME...]
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "remap"))

import plants  # noqa: E402
from plants import Edit  # noqa: E402


def one(file, old, new=""):
    return [Edit(file, old, new)]


PLANTS = {
    # the LCD
    "vcount-at-once": one("lcd.blood", "    sys.guest.lcd.vcount_written = true",
                          "    sys.guest.lcd.vcount = sys.guest.lcd.next_vcount"),
    "vcount-ignored": one("lcd.blood", "sys.guest.lcd.vcount_written = true", "sys.guest.lcd.vcount_written = false"),
    "vcount-511": one("lcd.blood", " || sys.guest.lcd.vcount == 511u32"),
    "vblank-again": one("lcd.blood", "if (stat & flag) != 0u32 { return }"),
    "vmatch-bit8": one("lcd.blood", " | ((stat & 0x80u32) << 1u32)"),
    "line-262": one("lcd.blood", "v == 262u32 {", "v == 261u32 {"),
    "stat-writable": one("lcd.blood", "STAT_FIXED: u32 = 0x47", "STAT_FIXED: u32 = 0x07"),
    "capture-mask": one("lcd.blood", "0xEF3F_1F1Fu32", "0xFFFF_FFFFu32"),
    "capture-read": one("lcd.blood", "        sys.guest.lcd.capture_cnt\n", "        0u32\n"),
    "capture-stays": one("lcd.blood", "sys.guest.lcd.capture_cnt &= 0x7FFF_FFFFu32\n"),
    "fifo-dead": one("lcd.blood", "if x < 256u32 {", "if false {"),
    "fifo-dispcnt-unseen": one("io.blood", "if num == ARM9 { lcd_sees_write(mut sys, width, at, val) }"),
    "fifo-capture-unseen": one("lcd.blood", "\n        || ((cnt & (1u32 << 25u32)) != 0u32 && ((cnt >> 29u32) & 3u32) != 0u32)"),
    # bus addresses
    "io-not-aligned": one("io.blood", "addr & ~((width >> 3u32) - 1u32) }", "addr }"),
    "bios-not-memory": one("io.blood", "if (num == ARM7 && addr < 0x4000u32) || (num == ARM9 && (addr & 0xFFFF_F000u32) == 0xFFFF_0000u32) { return TAG_RAM }"),
    # interrupts and halt
    "ie-high-half": one("irq.blood", "0x12u32 => if width == 16u32 {\n", "0x12u32 => if false {\n"),
    "arm7-if16": one("irq.blood", "0x14u32 => if width == 32u32 || (width == 16u32 && num == ARM9)",
                     "0x14u32 => if width == 32u32 || width == 16u32"),
    "arm7-needs-ime": one("irq.blood", "if num == ARM9 && (sys.guest.irq.ime[0u64]",
                          "if (sys.guest.irq.ime[num.to_u64()]"),
    "arm9-wakes-without-ime": one("irq.blood", "if num == ARM9 && (sys.guest.irq.ime[0u64] & 1u32) == 0u32 { return false }\n"),
    # timers
    "prescaler-256": one("timers.blood", "2u32 => 2u32, _ => 0u32", "2u32 => 3u32, _ => 0u32"),
    "dma7-no-timers": one("conductor.blood", "turn_record(mut sys, K_TURN_END, ARM7, 1u32)\n        run_timers(mut sys, mut ar, ARM7)\n",
                          "turn_record(mut sys, K_TURN_END, ARM7, 1u32)\n"),
    # system control
    "exmem-keeps-7": one("memctl.blood", "(new & 0xFF80u32) | (sys.guest.exmemcnt1 & 0x7Fu32)", "(new & 0xFF80u32)"),
    "biosprot-twice": one("memctl.blood", "width != 8u32 && sys.guest.biosprot == 0u32", "width != 8u32"),
    "wifiwait-unpowered": one("memctl.blood", "0x206u32 => if width == 16u32 && (sys.guest.powcnt2 & 2u32) != 0u32 {\n",
                              "0x206u32 => if width == 16u32 {\n"),
    # sleep
    "sleep-no-shift": one("events.blood", "sys.guest.events.list[n].time += offset\n"),
    "sleep-fires-late": one("events.blood", "sys.guest.events.list[n].time += offset",
                            "sys.guest.events.list[n].time = time + 1u64"),
    "sleep-arm9-timers": one("conductor.blood", "    sys.guest.timers.ts[0u64] = time\n"),
    "no-wake": one("irq.blood", "sys.guest.conductor.cpu_stop &= ~STOP_SLEEP\n"),
    "wake-starts-frame": one("conductor.blood",
                             "if (sys.guest.conductor.cpu_stop & STOP_WAKEUP) == 0u32 { start_frame(mut sys, mut ar) }",
                             "start_frame(mut sys, mut ar)"),
    # the geometry FIFO and DMA
    "stall-no-advance": one("conductor.blood", "ts = if to < target { to } else { target }", "ts = target"),
    "dma-ignores-stall": one("conductor.blood",
                             "if (sys.guest.conductor.cpu_stop & STOP_GX_STALL) == 0u32 { dma_run(mut sys, mut ar, channel) }",
                             "dma_run(mut sys, mut ar, channel)"),
}

if __name__ == "__main__":
    sys.exit(plants.main(PLANTS, HERE, __doc__))
