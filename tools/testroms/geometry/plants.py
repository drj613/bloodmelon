#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plants one error at a time in a copy of core/, rebuilds core/nds, and lists the geometry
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


def one(file, old, new="", count=1):
    return [Edit(file, old, new, count)]


POLL_16 = "0x0400_0600u32 => {\n            gx_run(mut sys, mut ar)\n            stat_with_stacks"
POLL_8 = "    gx_run(mut sys, mut ar)\n    let level: u32 = sys.guest.gx.fifo.num_occupied\n    let stat: u32"
STAT_32 = "0x0400_0600u32 => {\n            gx_run(mut sys, mut ar)\n            let level"


PLANTS = {
    # the FIFO, the pipe and the stall queue
    "pipe-of-3": one("gx_fifo.blood", "pipe.num_occupied < 4u32", "pipe.num_occupied < 3u32"),
    "fifo-of-255": one("gx_fifo.blood", "fifo.num_occupied >= 256u32", "fifo.num_occupied >= 255u32"),
    "refill-one": one("gx_fifo.blood", "        pipe_refill(mut sys)\n        pipe_refill(mut sys)\n",
                      "        pipe_refill(mut sys)\n"),
    "refill-late": one("gx_fifo.blood", "pipe.num_occupied <= 2u32", "pipe.num_occupied <= 1u32"),
    "stall-queue-kept": one("gx_fifo.blood", "fifo.num_occupied < 256u32 {", "fifo.num_occupied < 255u32 {"),
    "no-unstall": one("gx_fifo.blood", "{ gxfifo_unstall(mut sys) }", "{ }"),
    "push-not-busy": one("gx_fifo.blood", "0x11u32 | 0x12u32 => {", "0x11u32 => {"),
    "test-not-counted": one("gx_fifo.blood", "0x70u32 | 0x71u32 | 0x72u32 => {", "0x70u32 | 0x72u32 => {"),
    # packed commands and ports
    "no-zero-nop": one("gx_fifo.blood", "\n            || (sys.guest.gx.num_commands == 4u32 && sys.guest.gx.cur_command == 0u32)"),
    "bare-command-waits": one("gx_fifo.blood", "if sys.guest.gx.total_params > 0u32 { return }", "return"),
    "port-6-bits": one("gx_regs.blood", "(addr & 0x1FCu32) >> 2u32", "(addr & 0x0FCu32) >> 2u32"),
    "halfword-port": one("gx_regs.blood", "    let v: u32 = val & 0xFFFFu32\n",
                         "    let v: u32 = val & 0xFFFFu32\n    if addr >= 0x0400_0400u32 && addr < 0x0400_0440u32 { gx_fifo_port(mut sys, v) }\n"),
    "ports-need-rendering": one("gx_regs.blood", "if addr >= 0x0400_0400u32 && addr < 0x0400_0700u32 { return sys.guest.gx.geometry_enabled }",
                                "if addr >= 0x0400_0400u32 && addr < 0x0400_0700u32 { return sys.guest.gx.rendering_enabled }"),
    # the interrupt and DMA
    "irq-at-half": one("gx_fifo.blood", "1u32 => level < 128u32,", "1u32 => level <= 128u32,"),
    "irq-nearly-empty": one("gx_fifo.blood", "2u32 => level == 0u32,", "2u32 => level <= 1u32,"),
    "no-irq-on-read": one("gx_fifo.blood", "        gx_check_irq(mut sys, mut ar)\n    }\n    entry", "    }\n    entry"),
    "no-irq-on-mode": one("gx_regs.blood", "    gx_check_irq(mut sys, mut ar)\n}", "}"),
    "no-irq-on-if": one("irq.blood", "if num == ARM9 { gx_check_irq(mut sys, mut ar) }"),
    "no-dma-on-read": one("gx_fifo.blood", "        gx_check_dma(mut sys)\n        gx_check_irq"
                          "(mut sys, mut ar)\n", "        gx_check_irq(mut sys, mut ar)\n"),
    "dma-at-half": one("gx_fifo.blood", "fifo.num_occupied < 128u32 { check_dmas", "fifo.num_occupied <= 128u32 { check_dmas"),
    # time
    "bus-clock": one("gx_run.blood", "sys.guest.lines[0u64].ts >> 1u32", "sys.guest.lines[0u64].ts"),
    "runs-while-off": one("gx_run.blood", "!sys.guest.gx.geometry_enabled || "),
    "runs-after-swap": one("gx_run.blood", " || sys.guest.gx.geometry.flush_request != 0u32"),
    "never-finishes": one("gx_run.blood", "(sys.guest.gx.geometry.gx_stat & GXSTAT_BUSY) != 0u32 {\n            finish_work",
                          "false {\n            finish_work"),
    "busy-bits-stay": one("gx_run.blood", "        drop_busy_bits(mut sys)\n        execute_command",
                          "        execute_command"),
    "stall-costs-nothing": one("gx_run.blood", "if left < 0i32 { 0u32 } else { left.to_u32() }", "0u32"),
    # where the console calls the engine
    "no-run-after-slice": one("conductor.blood", "            gx_run(mut sys, mut ar)\n"),
    "no-run-on-stat8": one("gx_regs.blood", POLL_8, POLL_8.replace("    gx_run(mut sys, mut ar)\n", "")),
    "no-run-on-stat16": one("gx_regs.blood", POLL_16, POLL_16.replace("            gx_run(mut sys, mut ar)\n", "")),
    "no-run-on-stat32": one("gx_regs.blood", STAT_32, STAT_32.replace("            gx_run(mut sys, mut ar)\n", "")),
    "no-vblank": one("lcd.blood", "        gx_vblank(mut sys)\n"),
    "vblank-while-off": one("gx_run.blood", "if sys.guest.gx.geometry_enabled {\n", "if true {\n"),
    "power-swapped": one("lcd.blood", "(val >> 3u32) & 1u32, (val >> 2u32) & 1u32",
                         "(val >> 2u32) & 1u32, (val >> 3u32) & 1u32"),
    # what the CPU reads
    "stack-level-6-bits": one("gx_regs.blood", "(sys.guest.gx.geometry.pos_stack_pointer & 0x1Fu32) << 8u32",
                              "(sys.guest.gx.geometry.pos_stack_pointer & 0x3Fu32) << 8u32"),
    "half-flag-late": one("gx_regs.blood", "(if level < 128u32 { 1u32 << 25u32 }", "(if level <= 128u32 { 1u32 << 25u32 }"),
    "clip-stale": one("gx_regs.blood", "            sys.guest.gx.geometry.update_clip_matrix()\n"),
    "vec-matrix-4-wide": one("gx_regs.blood", "(word / 3u32 * 4u32 + word % 3u32)", "word"),
    "stack-error-sticks": one("gx_regs.blood", "g.geometry.gx_stat &= ~0x8000u32"),
    "overflow-flag-sticks": one("gx_regs.blood", "g.geometry.disp_cnt &= ~(val & 0x3000u32)"),
}

if __name__ == "__main__":
    sys.exit(plants.main(PLANTS, HERE, __doc__))
