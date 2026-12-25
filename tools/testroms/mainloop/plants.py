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


def more_cases(width, way, case):
    """Gives the ARM7 a register at a width at which it has none: the case goes in front of
    the interrupt controller's IME of that width."""
    if width == 8:
        head = "        0x0400_0208u32 => irq_%s(" % way
    else:
        head = "        0x0400_0208u32 | 0x0400_0210u32 | 0x0400_0214u32 => irq_%s(" % way
    head += "sys, ARM7, %du32" % width if way == "read" else "mut sys, mut ar, ARM7, %du32" % width
    if "%s" in case:
        case %= "v" if width == 8 else "val"
    return Edit("io7.blood", head, "        " + case + "\n" + head)


def register(arm):
    """Takes a register away from the ARM7 at one width."""
    return one("io7.blood", "        %s\n" % arm)


def line_test(line, extra=""):
    """The work of a line is skipped while a `VCOUNT` write is pending."""
    return one("lcd.blood", "if v == %du32 {" % line, "if v == %du32 && !sys.guest.lcd.vcount_written%s {" % (line, extra))


SHOWS = "((cnt & (1u32 << 25u32)) != 0u32 && ((cnt >> 29u32) & 3u32) != 0u32)"
WIFI_READ = "wifi_read(mut sys, mut ar, width, at)"
WIFI_WRITE = "wifi_write(mut sys, mut ar, width, at, val)"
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
    "ime-high-half": one("io9.blood", "0x0400_0208u32 => irq_write(mut sys, mut ar, ARM9, 8u32, addr, v)",
                         "0x0400_0208u32 | 0x0400_020Au32 | 0x0400_020Bu32 => irq_write(mut sys, mut ar, ARM9, 8u32, addr & ~3u32, v)"),
    "ie-high-half": one("irq.blood", "0x12u32 => {\n", "0x12u32 => if false {\n"),
    "arm7-if16": one("io7.blood", "0x0400_0208u32 | 0x0400_0210u32 | 0x0400_0212u32 => irq_write(",
                     "0x0400_0208u32 | 0x0400_0210u32 | 0x0400_0212u32 | 0x0400_0214u32 => irq_write("),
    "arm7-needs-ime": one("irq.blood", "if num == ARM9 && (sys.guest.irq.ime[0u64]",
                          "if (sys.guest.irq.ime[num.to_u64()]"),
    "arm9-wakes-without-ime": one("irq.blood", "if num == ARM9 && (sys.guest.irq.ime[0u64] & 1u32) == 0u32 { return false }\n"),
    # timers
    "prescaler-256": one("timers.blood", "2u32 => 2u32, _ => 0u32", "2u32 => 3u32, _ => 0u32"),
    "dma7-no-timers": one("conductor.blood", "ARM7, 1u32) }\n    count_turn_end(mut sys)\n    run_timers(mut sys, mut ar, ARM7)\n",
                          "ARM7, 1u32) }\n    count_turn_end(mut sys)\n"),
    "timer3-unread": [Edit(f, old, " => timer_read(") for f in ("io9.blood", "io7.blood")
                      for old in (" | 0x0400_010Cu32 | 0x0400_010Eu32 => timer_read(", " | 0x0400_010Cu32 => timer_read(")],
    # system control
    "postflg9-bits": one("io9.blood", "(val | (sys.guest.io9.postflg & 1u32)) & 3u32",
                         "val | (sys.guest.io9.postflg & 1u32)"),
    "exmem7-bits": one("io7.blood", "(val & 0x007Fu32)", "(val & 0xFFFFu32)"),
    "exmem7-read-width": [more_cases(width, "read", "0x0400_0204u32 => sys.guest.exmemcnt1,") for width in (8, 32)],
    "exmem7-write-width": [more_cases(width, "write", "0x0400_0204u32 => write_exmemcnt7(mut sys, mut ar, %s),")
                           for width in (8, 32)],
    "wifiwait-read-width": [more_cases(8, "read", "0x0400_0206u32 => if (sys.guest.powcnt2 & 2u32) != 0u32 "
                                                  "{ sys.guest.wifiwaitcnt } else { 0u32 },")],
    "wifiwait-write-width": [more_cases(8, "write", "0x0400_0206u32 => write_wifiwaitcnt(mut sys, mut ar, %s),")],
    "wramcnt-2-bits": one("bus.blood", "sys.guest.wramcnt = val\n", "sys.guest.wramcnt = val & 3u32\n"),
    "powcnt2-bits": one("io7.blood", "sys.guest.powcnt2 = val & 3u32", "sys.guest.powcnt2 = val & 0xFFFFu32"),
    "exmem-keeps-7": one("io9.blood", "(new & 0xFF80u32) | (sys.guest.exmemcnt1 & 0x007Fu32)", "(new & 0xFF80u32)"),
    "biosprot-twice": one("io7.blood", "if sys.guest.biosprot == 0u32 { sys.guest.biosprot = val & 0xFFFEu32 }",
                          "sys.guest.biosprot = val & 0xFFFEu32"),
    "wifiwait-unpowered": one("io7.blood", "(sys.guest.powcnt2 & 2u32) == 0u32 || val == sys.guest.wifiwaitcnt",
                              "val == sys.guest.wifiwaitcnt"),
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
    # the SPI bus and the clock chip
    "spi-read8": register("0x0400_01C2u32 => spi_read(sys, 8u32, addr),"),
    "spi-read16": register("0x0400_01C0u32 | 0x0400_01C2u32 => spi_read(sys, 16u32, addr),"),
    "spi-read32": register("0x0400_01C0u32 => spi_read(sys, 32u32, addr),"),
    "spi-write8": register("0x0400_01C2u32 => spi_write(mut sys, mut ar, 8u32, addr, v),"),
    "spi-write16": register("0x0400_01C0u32 | 0x0400_01C2u32 => spi_write(mut sys, mut ar, 16u32, addr, v),"),
    "spi-write32": register("0x0400_01C0u32 => spi_write(mut sys, mut ar, 32u32, addr, val),"),
    "rtc-read8": register("0x0400_0138u32 => rtc_read(sys, 8u32, addr),"),
    "rtc-read16": register("0x0400_0138u32 => rtc_read(sys, 16u32, addr),"),
    "rtc-read32": register("0x0400_0138u32 => rtc_read(sys, 32u32, addr),"),
    "rtc-write8": register("0x0400_0138u32 => rtc_write(mut sys, mut ar, 8u32, addr, v),"),
    "rtc-write16": register("0x0400_0138u32 => rtc_write(mut sys, mut ar, 16u32, addr, v),"),
    "rtc-write32": register("0x0400_0138u32 => rtc_write(mut sys, mut ar, 32u32, addr, val),"),
    "spi-no-irq": one("chips.blood", "{ set_irq(mut sys, mut ar, ARM7, IRQ_SPI) }", "{ }"),
    "rtc-no-irq": one("chips.blood", "{ set_irq(mut sys, mut ar, ARM7, IRQ_RTC) }", "{ }"),
    "rcnt-ignored": one("chips.blood", "{ sys.guest.io7.rcnt }", "{ 0x8100u32 }"),
    "spi-periodic": one("chips.blood", "EVENT_SPI, false,", "EVENT_SPI, true,"),
    "rtc-one-shot": one("chips.blood", "EVENT_RTC, periodic,", "EVENT_RTC, false,"),
    "no-firmware": one("runner.blood", "    firmware_generate(mut sys, mut ar)\n"),
    # power off
    "power-stays-on": one("chips.blood", "    sys.guest.conductor.off = true\n"),
    "power-off-cuts-slice": one("conductor.blood", "ts < sys.guest.conductor.slice_end {",
                                "ts < sys.guest.conductor.slice_end && !sys.guest.conductor.off {"),
    "power-off-frame-goes-on": one("conductor.blood", " || sys.guest.conductor.off { return end_frame(mut sys) }",
                                   " { return end_frame(mut sys) }"),
    # the Wi-Fi unit in the console
    "wifi-no-reset": one("chips.blood", "    wifi_reset(mut sys, mut ar, header[0..512])\n"),
    "wifi-power-ignored": one("chips.blood", "    wifi_set_power(mut sys, powcnt2)\n"),
    "wifi-power-bit": one("io7.blood", "wifi_power(mut sys, val & 2u32)", "wifi_power(mut sys, (val & 1u32) << 1u32)"),
    "wifi-power-unrecorded": one("chips.blood", "    if recording(sys) { record_wifi_power(mut sys, powcnt2) }\n"),
    "wifi-not-ticked": one("events.blood", "        wifi_tick(mut sys, mut ar)\n"),
    "wifi-one-shot": one("chips.blood", "EVENT_WIFI, periodic,", "EVENT_WIFI, false,"),
    "wifi-not-cancelled": one("chips.blood", "{ cancel_event(mut sys, EVENT_WIFI) }", "{ }"),
    "wifi-irq-23": one("chips.blood", "IRQ_WIFI: u32 = 24", "IRQ_WIFI: u32 = 23"),
    "wifi-irq-arm9": one("chips.blood", "ARM7, IRQ_WIFI)", "ARM9, IRQ_WIFI)"),
    "wifi-read8": one("io.blood", WIFI_READ, "wifi_read(mut sys, mut ar, std.num.max(width, 16u32), at)"),
    "wifi-read-unaligned": one("io.blood", WIFI_READ, "wifi_read(mut sys, mut ar, width, addr)"),
    "wifi-write-unaligned": one("io.blood", WIFI_WRITE, "wifi_write(mut sys, mut ar, width, addr, val)"),
    "wifi-write8": one("io.blood", WIFI_WRITE, "wifi_write(mut sys, mut ar, std.num.max(width, 16u32), at, val)"),
    "wifi-write32": one("io.blood", WIFI_WRITE, "wifi_write(mut sys, mut ar, std.num.min(width, 16u32), at, val)"),
    "wifi-on-arm9": [Edit("io.blood", "(num == ARM7 && at >= 0x0480_0000u32)", "at >= 0x0480_0000u32", 2)],
}

if __name__ == "__main__":
    sys.exit(plants.main(PLANTS, HERE, __doc__))
