# render3d-vectors

Test vectors for [the 3D rasteriser](../../core/render3d) from the melonDS reference core, and
the checker that compares the Blood rasteriser with them. Test tooling, not part of the core.

A vector file holds, frame by frame, what the software renderer reads (the polygon list in
drawing order, vertices, render registers and tables, texture and palette memory) and what it
produces (both layers of the colour, depth and attribute buffers, and the 192 lines the 2D engine
receives).

## Build

The reference is upstream melonDS commit `94f9bf534cdd1e8f89232607241aef6ca9f23882`. Its source
tree is only read. Needs Linux, GCC, CMake, make, zlib and Python 3; the Blood side needs
Blood 0.0.23.

```sh
cmake -S tools/render3d-vectors -B .work/r3dvec -DMELONDS_SRC=$PWD/melonDS
cmake --build .work/r3dvec -j2
```

## Use

```sh
.work/r3dvec/r3dvec gen .work/constructed
python3 tools/render3d-vectors/run.py --work .work/r3dcheck .work/constructed.*.r3d
python3 tools/render3d-vectors/plant.py --work .work/plants .work/constructed.*.r3d
python3 tools/render3d-vectors/run.py --work .work/r3dcheck --bench 6 --reference .work/r3dvec/r3dvec .work/constructed.*.r3d
```

The last command times both renderers. Instruction counts repeat from run to run; cycle
counts depend on what else the machine is doing.

| Command | What it does |
|---|---|
| `r3dvec gen [--frames N] [--seed S] OUT` | draws constructed scenes (512 by default) with the reference and writes `OUT.<n>.r3d`, 64 frames a file |
| `r3dvec dump --rom R [--save S] [--state T] [--input I] --frames N [--every K] OUT` | records every Kth of N frames of a ROM you supply |
| `r3dvec bench [--repeat N] FILE...` | instructions and cycles a frame of the reference renderer |
| `run.py --work DIR VECTORS...` | builds the checker and compares; `--bench N` counts instead, over N rounds |
| `run.py --work DIR --bench N --reference R3DVEC VECTORS...` | instructions and lowest cycles a frame of both renderers, counted in turn N times |
| `plant.py --work DIR VECTORS...` | puts ten errors into a copy of the rasteriser, one at a time, and checks that the vectors catch each |

The checker prints the first differences with the file and frame, and exits with 1 if there is
any. It runs each file twice: drawing every frame, and skipping the frames marked as not wanted
that have no shadow mask.

Constructed frames cover every polygon mode, shadow masks and shadows, wireframe, every texture
format with repeat, flip and clamp, W and Z buffering, equal-depth tests, edge marking, fog,
antialiasing, the clear bitmap, degenerate polygons and vertices anywhere in the 9-bit by 8-bit
range.

Recordings of a ROM contain its graphics. Keep them out of the repository.

## File format

Little-endian. A header of the bytes `R3DVEC1` and a zero, the number of frames (u32) and a zero
word. Then each frame:

| Field | Size in bytes |
|---|---|
| flags (1: texture memory follows, else it is unchanged; 2: picture not wanted; 4: differs if the skipped frames before it were not drawn), DISP3DCNT, alpha reference, fog colour, fog offset, fog shift, clear attribute 1, clear attribute 2, X scroll | 9 x 4 |
| toon table, edge table, fog density table, 2 bytes of padding | 64 + 16 + 34 + 2 |
| vertex count, polygon count | 2 x 4 |
| vertices: screen x, y, colour r, g, b (s32 each), texture s, t (s16 each) | 24 each |
| polygons, in drawing order: vertex count (u32), 10 vertex indices (u16), 10 Z (s32), 10 W (s32), attribute, texture parameter, palette base, flags (1 W-buffer, 2 degenerate, 4 facing the view, 8 shadow mask, 16 shadow), top vertex, bottom vertex, top line, bottom line (u32 or s32) | 136 each |
| texture memory and texture palette memory, if flagged | 524288 + 131072 |
| colour (2 layers), depth (2 layers), attributes (2 layers), scrolled lines: 256 x 192 words a plane | 7 x 196608 |

## Limits

- The vectors hold texture memory as the reference flattens it. Bank mapping is not tested.
- A frame is drawn in one step: registers and memory do not change between its lines.
- The threaded renderer, a frame the reference leaves undrawn because nothing changed, and a
  frame it aborts in the middle are outside these calls.
- After a skipped frame only the top layer is compared, since `skip` does not bring the lower one
  up to date. Where that reaches the picture, the checker requires the rasteriser's `inexact` flag
  instead.
- The constructed scenes are random within their kind. A combination they do not draw is
  untested.
- The instruction and cycle counts need `perf_event_open`.
