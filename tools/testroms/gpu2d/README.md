# Programs for the 2D engines

The console keeps the 2D engines' registers and counters whether or not it draws, and a
recorded run of ordinary software moves few of them and shows little of what they draw.
These DS programs do: some write every register at every width, switch engines and layers
off and on in the middle of a frame, change windows, mosaic sizes and affine reference
points between lines, move VCOUNT across the ends of a frame and feed the display FIFO.
Others show a scene of backgrounds and sprites made of pseudo-random bytes and change what
the screens do with it.

## Run

The check uses the runner of the [remap programs](../remap/README.md), which needs clang,
ld.lld, Python 3, a refcore built with `-DREFCORE_HOOKS=ON`, and a build of
[core/nds](../../../core/README.md).

    ./check.py --ref REFCORE --core NDS

`--work DIR` keeps the ROMs, streams and savestates, `--replay-option` passes an option to every
replay (`--replay-option=--rederive`, `--replay-option=--pause=1000`), and names select programs.
The exit status is 0 when every program agrees.

For each program the replay compares every value it reads, every call it makes and every
line it draws, and after each frame the RAM and register hashes, the `GP2A`, `GP2B` and `GPUG`
sections of the two savestates and the finished picture. Then it replays the program once more
with `--draw 10`, which draws some of the frames, and compares the same except the pictures:
what a skipped frame leaves behind shows there or in the drawn frames.
`--replay-option=--draw --replay-option=skip` runs them with no frame drawn, and another
number in place of `skip` draws other frames.

A program that has to be looked at in the middle of a frame writes VCOUNT 511, so that the
frame ends at that line's HBlank with no counter reset.

## Programs

| Case | What it does |
|---|---|
| `regs` | every register of both engines at 8, 16 and 32 bits, read back with the engines on and off, by the ARM9 and a DMA channel; the ARM7 tries the same addresses; BG0HOFS with 3D rendering on and off |
| `counters` | mosaic sizes, affine reference points, layer enables, forced blank and engine power changed in mid-frame; windows that wrap or are left off; VCOUNT written across 192, 215 and 262; VRAM written under the engines' views |
| `fifo` | the display FIFO fed by the CPU at each width and by its DMA, seen in mid-frame and at VBlank |
| `scene` | mosaic on every layer with sizes that change at every line, sprite palettes from banks F and G, object windows, the background modes, blending and OAM rewritten in mid-frame |
| `screen` | master brightness at every step, both engines' display modes, the screens swapped and switched off, engines off in mid-frame, and VCOUNT written so that rows keep what an older frame left |
| `kept` | a sprite line that an engine that is off keeps, shown frames later with the mosaic sizes, DISPCNT and OAM changed in between |
| `poweroff` | the ARM7 turns the console off in mid-frame |
