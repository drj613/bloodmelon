# Programs for display capture

Display capture writes lines of the picture into video memory, where the program reads them.
They must be right even in a frame that the host does not draw, where the core skips
everything else. A recorded run of ordinary software seldom captures. These DS programs
capture from every source and at every size, and change what a capture depends on while it
runs.

## Run

The check uses the runner of the [remap programs](../remap/README.md), which needs clang,
ld.lld, Python 3, a refcore built with `-DREFCORE_HOOKS=ON`, and a build of
[core/nds](../../../core/README.md).

    ./check.py --ref REFCORE --core NDS

`--work DIR` keeps the ROMs, streams and savestates, and names select programs. The exit
status is 0 when every program agrees.

Each program runs once on the reference. The core then replays it five times: with every
frame drawn, with none, with none on a console that has no picture block, and twice with
frames drawn at random. Each replay compares every call, every eight bytes that capture
writes and the hashes of all memory after each frame. The check then compares every section
of the last savestate.

The core cannot always make a 3D picture that a frame left out (see
[Known limits](../../../core/README.md#known-limits)). It must then stop before it captures a
wrong line. A program with a line `@ stops: TEXT` must stop with that text when no frame is
drawn, and agree with the reference when every frame is.

## Programs

| Case | What it does |
|---|---|
| `banks` | read and write the same bank, wrap bank D, unmap a source and a destination, use 128 × 128 copies and blends, and change master brightness |
| `oam_latch` | move a sprite on line 48. The capture must use its old position on line 48 and its new position on line 49 |
| `zero_weight` | blend with a zero weight for source A after its 3D picture is gone |
| `sizes` | engine A's line at every size and offset, into two banks |
| `weights` | every pair of blend weights, those above 16 too, a pair to a line |
| `sources` | each mode with both sources A, both sources B, BG0 in 2D and 3D, every read offset and every display mode of engine A |
| `random` | two random writes in every HBlank: `DISPCAPCNT`, `DISPCNT`, `POWCNT1`, the banks, OAM, mosaic, scrolling and master brightness |
| `views` | banks captured into at an offset where the lines wrap, seen again as backgrounds and as a texture |
| `both_screens` | 3D on both screens: a frame shows its 3D picture on one and captures it for the other, with a new picture in each frame, then in every second |
| `vcount` | `VCOUNT` written while a frame captures: lines left out, captured twice or captured in the next frame |
| `power_lost` | 3D rendering switched off between the drawing of a picture and its capture. The core stops |
| `line_lost` | a VBlank that takes new polygons with no line 215 after it to draw them. The core stops |
| `mask_lost` | a shadow mask drawn without antialiasing after a picture that nothing read. The core stops |

## What catches an error

`plants.py` puts one error at a time into a copy of core/, rebuilds core/nds and runs every
program. It fails unless the unchanged source passes all of them and a program catches every
error.

    ./plants.py --ref REFCORE --work "$TMPDIR/plants"

On Blood 0.0.23 the unchanged core passed all 13 programs. Seven programs suffice to
catch all 26 changes. The third column names one of those seven for each change. The
last column counts all programs that catch it, once per program even if several draw
settings disagree.

| Change | Error | Example | Count |
|---|---|---|---:|
| `begins-early` | begin before line 0 | `random` | 1 |
| `begins-late` | begin on line 1 | `line_lost` | 13 |
| `ends-early` | stop on line 191 | `line_lost` | 13 |
| `ends-late` | stop on line 193 | `vcount` | 6 |
| `only-drawn` | capture only when drawing | `line_lost` | 13 |
| `zero-weight` | require source A even with weight zero | `zero_weight` | 1 |
| `screens-on` | require powered screens | `random` | 1 |
| `engine-on` | require engine A power | `random` | 1 |
| `display-mode-1` | require display mode 1 | `random` | 3 |
| `before-screens` | capture before displaying the row | `random` | 1 |
| `before-engine-b` | compose engine B after the write | `line_lost` | 12 |
| `engine-b-first` | compose engine B before engine A | `line_lost` | 12 |
| `engine-a-forgotten` | omit updates to engine A on skipped rows | `line_lost` | 10 |
| `after-sprites` | prepare the next row's sprites before capture | `line_lost` | 13 |
| `row-for-vcount` | use the line number in place of VCOUNT | `vcount` | 1 |
| `bg0-without-3d` | omit the 3D background when composing source A | `random` | 4 |
| `3d-if-shown` | read the 3D layer only if the screen shows it | `line_lost` | 6 |
| `picture-before` | reuse a previous 3D picture | `line_lost` | 7 |
| `with-brightness` | capture the displayed pixels after brightness | `random` | 3 |
| `oam-of-now` | read sprite attributes again on the captured line | `oam_latch` | 1 |
| `last-line-empty` | leave the last line empty | `line_lost` | 12 |
| `not-marked` | omit video memory invalidation | `random` | 4 |
| `marked-in-bank` | keep invalidation inside the destination bank | `random` | 4 |
| `power-off-unnoticed` | reuse a picture after power-off | `power_lost` | 1 |
| `line-215-unnoticed` | ignore a missing line 215 | `line_lost` | 1 |
| `mask-unnoticed` | ignore an inexact shadow mask | `mask_lost` | 1 |

## Limits

- No program takes a snapshot. `capture_tests.blood` restores one in the middle of a capture.
- The CPU feeds the display FIFO only in the [2D engine programs](../gpu2d/README.md). Here a
  DMA channel does.
