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


def line_test(line, extra=""):
    """The work of a line is skipped while a `VCOUNT` write is pending."""
    return one("lcd.blood", "if v == %du32 {" % line, "if v == %du32 && !sys.guest.lcd.vcount_written%s {" % (line, extra))


SHOWS = "((cnt & (1u32 << 25u32)) != 0u32 && ((cnt >> 29u32) & 3u32) != 0u32)"
BIOS7 = "(num == ARM7 && addr < 0x4000u32)"
BIOS9 = "(num == ARM9 && (addr & 0xFFFF_F000u32) == 0xFFFF_0000u32)"


PLANTS = {
    # the LCD
    "vcount-at-once": one("lcd.blood", "    sys.guest.lcd.vcount_written = true",
                          "    sys.guest.lcd.vcount = sys.guest.lcd.next_vcount"),
    "vcount-ignored": one("lcd.blood", "sys.guest.lcd.vcount_written = true", "sys.guest.lcd.vcount_written = false"),
    "vcount-tested-early": [
        Edit("lcd.blood", "    if v == 0u32 {\n",
             "    let seen: u32 = if sys.guest.lcd.vcount_written { sys.guest.lcd.next_vcount } else { v }\n    if seen == 0u32 {\n"),
        Edit("lcd.blood", "} else if v == 192u32 {", "} else if seen == 192u32 {"),
        Edit("lcd.blood", "} else if v == 262u32 {", "} else if seen == 262u32 {"),
    ],
    "line-0-waits": line_test(0),
    "line-192-waits": line_test(192),
    "line-262-waits": line_test(262),
    "vcount-511": one("lcd.blood", " || sys.guest.lcd.vcount == 511u32"),
    "vblank-again": one("lcd.blood", "if (stat & flag) != 0u32 { return }"),
    "vmatch-bit8": one("lcd.blood", " | ((stat & 0x80u32) << 1u32)"),
    "line-262": one("lcd.blood", "v == 262u32 {", "v == 261u32 {"),
    "stat-writable": one("lcd.blood", "STAT_FIXED: u32 = 0x47", "STAT_FIXED: u32 = 0x07"),
    "capture-mask": one("lcd.blood", "0xEF3F_1F1Fu32", "0xFFFF_FFFFu32"),
    "capture-read": one("lcd.blood", "        sys.guest.lcd.capture_cnt\n", "        0u32\n"),
    "capture-stays": one("lcd.blood", "sys.guest.lcd.capture_cnt &= 0x7FFF_FFFFu32\n"),
    "fifo-dead": one("lcd.blood", "if x < 256u32 {", "if false {"),
    "fifo-dispcnt-unseen": one("stream.blood",
                               "if num == ARM9 && addr >> 2u32 == DISPCNT_WORD { lcd_sees_write(mut sys, width, aligned(width, addr), val) }"),
    "fifo-capture-unseen": one("lcd.blood", "\n        || ((cnt & (1u32 << 25u32)) != 0u32 && ((cnt >> 29u32) & 3u32) != 0u32)"),
    "capture-enable-stays": one("lcd.blood", "            sys.guest.lcd.capture_enable = false\n"),
    "fifo-any-source": one("lcd.blood", SHOWS, "((cnt >> 29u32) & 3u32) != 0u32"),
    "fifo-without-source": one("lcd.blood", SHOWS, "(cnt & (1u32 << 25u32)) != 0u32"),
    "gx-power-swapped": one("lcd.blood", "(val >> 3u32) & 1u32, (val >> 2u32) & 1u32",
                            "(val >> 2u32) & 1u32, (val >> 3u32) & 1u32"),
    # bus addresses
    "io-not-aligned": one("io.blood", "addr & ~((width >> 3u32) - 1u32) }", "addr }"),
    "bios-not-memory": one("io.blood", "if (num == ARM7 && addr < 0x4000u32) || (num == ARM9 && (addr & 0xFFFF_F000u32) == 0xFFFF_0000u32) { return TAG_RAM }"),
    "bios7-on-arm9": one("io.blood", BIOS7, "(addr < 0x4000u32)"),
    "bios9-on-arm7": one("io.blood", BIOS9, "((addr & 0xFFFF_F000u32) == 0xFFFF_0000u32)"),
    "bios7-too-long": one("io.blood", BIOS7, "(num == ARM7 && addr <= 0x4000u32)"),
    "bios9-too-long": one("io.blood", BIOS9, "(num == ARM9 && addr >= 0xFFFF_0000u32 && addr <= 0xFFFF_1000u32)"),
    # interrupts and halt
    "ime-high-half": one("irq.blood", "0x08u32 => {\n", "0x08u32 | 0x0Au32 | 0x0Bu32 => {\n"),
    "ie-high-half": one("irq.blood", "0x12u32 => if width == 16u32 {\n", "0x12u32 => if false {\n"),
    "arm7-if16": one("irq.blood", "0x14u32 => if width == 32u32 || (width == 16u32 && num == ARM9)",
                     "0x14u32 => if width == 32u32 || width == 16u32"),
    "arm7-needs-ime": one("irq.blood", "if num == ARM9 && (sys.guest.irq.ime[0u64]",
                          "if (sys.guest.irq.ime[num.to_u64()]"),
    "arm9-wakes-without-ime": one("irq.blood", "if num == ARM9 && (sys.guest.irq.ime[0u64] & 1u32) == 0u32 { return false }\n"),
    # timers
    "prescaler-256": one("timers.blood", "2u32 => 2u32, _ => 0u32", "2u32 => 3u32, _ => 0u32"),
    "dma7-no-timers": one("conductor.blood", "ARM7, 1u32) }\n    count_turn_end(mut sys)\n    run_timers(mut sys, mut ar, ARM7)\n",
                          "ARM7, 1u32) }\n    count_turn_end(mut sys)\n"),
    "timer3-unread": one("io.blood", "0x0100_0042u32 | 0x0100_0043u32 => timer_read(", "0x0100_0042u32 => timer_read("),
    # system control
    "postflg9-bits": one("memctl.blood", "(val | (sys.guest.memctl.postflg9 & 1u32)) & 3u32",
                         "val | (sys.guest.memctl.postflg9 & 1u32)"),
    "exmem7-bits": one("memctl.blood", "(val & 0x7Fu32)", "(val & 0xFFFFu32)"),
    "exmem7-read-width": one("memctl.blood", "0x204u32 => if width == 16u32 { sys.guest.exmemcnt1 } else { 0u32 },",
                             "0x204u32 => sys.guest.exmemcnt1,"),
    "exmem7-write-width": one("memctl.blood", "0x204u32 => if width == 16u32 { set_exmemcnt7(mut sys, mut ar, val) },",
                              "0x204u32 => set_exmemcnt7(mut sys, mut ar, val),"),
    "wifiwait-read-width": one("memctl.blood", "if width == 16u32 && (sys.guest.powcnt2 & 2u32) != 0u32 { sys.guest.wifiwaitcnt }",
                               "if (sys.guest.powcnt2 & 2u32) != 0u32 { sys.guest.wifiwaitcnt }"),
    "wifiwait-write-width": one("memctl.blood", "0x206u32 => if width == 16u32 && (sys.guest.powcnt2 & 2u32) != 0u32 {\n",
                                "0x206u32 => if (sys.guest.powcnt2 & 2u32) != 0u32 {\n"),
    "wramcnt-2-bits": one("bus.blood", "sys.guest.wramcnt = val\n", "sys.guest.wramcnt = val & 3u32\n"),
    "powcnt2-bits": one("memctl.blood", "sys.guest.powcnt2 = val & 3u32", "sys.guest.powcnt2 = val & 0xFFFFu32"),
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
