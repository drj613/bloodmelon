# Programs for the 2D engines' state

The console keeps the 2D engines' registers and counters when nothing draws its screens, and a
recorded run of ordinary software moves few of them. These DS programs do: they write every
register at every width, switch engines and layers off and on in the middle of a frame, change
windows, mosaic sizes and affine reference points between lines, move VCOUNT across the ends of
a frame and feed the display FIFO.

## Run

The check uses the runner of the [remap programs](../remap/README.md), which needs clang,
ld.lld, Python 3, a refcore built with `-DREFCORE_HOOKS=ON`, and a build of
[core/nds](../../../core/README.md).

    ./check.py --ref REFCORE --core NDS

`--work DIR` keeps the ROMs, streams and savestates, `--replay-option` passes an option to every
replay (`--replay-option=--rederive`, `--replay-option=--pause=1000`), and names select programs.
The exit status is 0 when every program agrees.

For each program the replay compares every value it reads and every call it makes, and after
each frame the `GP2A`, `GP2B` and `GPUG` sections of the two savestates.

A program that has to be looked at in the middle of a frame writes VCOUNT 511, so that the
frame ends at that line's HBlank with no counter reset.

## Programs

| Case | What it does |
|---|---|
| `regs` | every register of both engines at 8, 16 and 32 bits, read back with the engines on and off, by the ARM9 and a DMA channel; the ARM7 tries the same addresses; BG0HOFS with 3D rendering on and off |
| `counters` | mosaic sizes, affine reference points, layer enables, forced blank and engine power changed in mid-frame; windows that wrap or are left off; VCOUNT written across 192, 215 and 262; VRAM written under the engines' views |
| `fifo` | the display FIFO fed by the CPU at each width and by its DMA, seen in mid-frame and at VBlank |
