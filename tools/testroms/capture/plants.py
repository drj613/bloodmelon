#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plants one error at a time in a copy of core/, rebuilds core/nds, and lists the capture
programs that catch it. See README.md.

    plants.py --ref REFCORE --work DIR [--jobs N] [NAME...]
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "remap"))

import check  # noqa: E402
import plants  # noqa: E402
from plants import Edit  # noqa: E402


def one(file, old, new=""):
    return [Edit(file, old, new)]


OUTPUT = "../render2d/output.blood"
BEGIN = "        if (sys.guest.lcd.capture_cnt & 0x8000_0000u32) != 0u32 { sys.guest.lcd.capture_enable = true }\n"
END = ("        if sys.guest.lcd.capture_enable {\n"
       "            sys.guest.lcd.capture_cnt &= 0x7FFF_FFFFu32\n"
       "            sys.guest.lcd.capture_enable = false\n"
       "        }\n")
SKIPPED = "    if sys.guest.lcd.capture_enable {\n        capture_row("
COMPOSE = "    if composes { compose("
ENGINE_B = "    skip_composing(mut sys, mut ar, 1u64, row)\n"
CAPTURED = ("        sys.guest.video.disp_fifo_buffer, mut ar.b[VRAM..VRAM + 0x8_0000u64])\n"
            "    captured(mut sys, ar, vcount, block)\n")
ROW = ("        if line < 192u32 {\n"
       "            draw_row(mut sys, mut ar, line, vcount)\n"
       "            if failed(sys) { return }\n"
       "        }\n")
SPRITES = "        if line < 191u32 { draw_sprite_lines(mut sys, mut ar, line + 1u32) }\n"
SCREENS = "        screen_a(a.disp_cnt, control, vcount, line_a, fifo, lcdc, mut out_a)\n"
CAPTURE = ("        if control.capture_enable {\n"
           "            written = capture(a.disp_cnt, control, vcount, line_a, line_3d, fifo, mut lcdc)\n"
           "        }\n")


def end_at(line):
    """The capture ends at the start of another line than 192."""
    return [Edit("lcd.blood", END),
            Edit("lcd.blood", "    } else if v == 192u32 {\n",
                 "    } else if v == %du32 {\n%s    } else if v == 192u32 {\n" % (line, END))]


def only_if(test):
    """A frame that is not drawn captures a line only under a condition of its own."""
    return one("draw.blood", SKIPPED, SKIPPED.replace("capture_enable {", "capture_enable && %s {" % test))


PLANTS = {
    # when a frame captures
    "begins-early": [Edit("lcd.blood", BEGIN), Edit("lcd.blood", "    } else if v == 262u32 {\n",
                                                    "    } else if v == 262u32 {\n" + BEGIN)],
    "begins-late": one("lcd.blood", "    if v == 0u32 {\n" + BEGIN, "    if v == 1u32 {\n" + BEGIN),
    "ends-early": end_at(191),
    "ends-late": end_at(193),
    "only-drawn": only_if("false"),
    "zero-weight": one("capture.blood", " || (mode >= 2u32 && (cnt & 31u32) == 0u32)"),
    "screens-on": only_if("sys.guest.video.screens_enabled"),
    "engine-on": only_if("sys.guest.video.engine[0u64].enabled"),
    "display-mode-1": only_if("((sys.guest.video.engine[0u64].disp_cnt >> 16u32) & 3u32) == 1u32"),
    # the place among the other work of an HBlank
    "before-screens": [Edit(OUTPUT, CAPTURE), Edit(OUTPUT, SCREENS, CAPTURE + SCREENS)],
    "before-engine-b": [Edit("capture.blood", ENGINE_B), Edit("capture.blood", CAPTURED, CAPTURED + ENGINE_B)],
    "engine-b-first": [Edit("capture.blood", ENGINE_B), Edit("capture.blood", COMPOSE, ENGINE_B + COMPOSE)],
    "engine-a-forgotten": one("capture.blood", "    else { skip_composing(mut sys, mut ar, 0u64, row) }\n"),
    "after-sprites": one("lcd.blood", ROW + SPRITES, SPRITES + ROW),
    # the pixels
    "row-for-vcount": one("capture.blood", "output_control(sys), vcount, line_a", "output_control(sys), row, line_a"),
    "bg0-without-3d": one("capture.blood", "(reads is .Layer3d || (composes && shows_3d(sys.guest.video.engine[0u64])))",
                          "reads is .Layer3d"),
    "3d-if-shown": one("draw.blood", "(shows_3d(sys.guest.video.engine[0u64]) || capture_reads(sys, vcount) is .Layer3d)",
                       "shows_3d(sys.guest.video.engine[0u64])"),
    "picture-before": one("renderer3d.blood", "    if sys.host.renderer[0u64].holds != sys.guest.gx.pictures "
                          "&& !draw_late(mut sys, ar) { return false }\n"),
    "with-brightness": one(OUTPUT, "capture(a.disp_cnt, control, vcount, line_a, line_3d,",
                           "capture(a.disp_cnt, control, vcount, out_a, line_3d,"),
    "oam-of-now": one("draw.blood", "ar, 0u64, line, true)", "ar, 0u64, line, false)"),
    "last-line-empty": one("capture.blood", "if vcount >= height ", "if vcount + 1u32 >= height "),
    # what later looks at the bank
    "not-marked": one("capture.blood", "            vram_mark_capture(mut sys.guest.vram, b)\n"),
    "marked-in-bank": one("capture.blood", "vram_mark_capture(mut sys.guest.vram, b)",
                          "vram_mark_capture(mut sys.guest.vram, ((sys.guest.lcd.capture_cnt >> 8u32) & 0x300u32) | (b & 0xFFu32))"),
    # a picture that is gone
    "power-off-unnoticed": one("gx_run.blood", "    if rendering == 0u32 && sys.guest.gx.rendering_enabled "
                               "{ replace_inputs(mut sys.guest.gx, .PoweredOff) }\n"),
    "line-215-unnoticed": one("gx_run.blood", "            if !sys.guest.gx.render_frame_identical "
                              "{ replace_inputs(mut sys.guest.gx, .Replaced) }\n"),
    "mask-unnoticed": one("../render3d/raster.blood", "            carry.inexact = true\n"),
}

if __name__ == "__main__":
    sys.exit(plants.main(PLANTS, HERE, __doc__, check.record, check.replay))
