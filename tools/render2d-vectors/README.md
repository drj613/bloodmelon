# render2d-vectors

Test vectors for [the 2D renderer](../../core/render2d) from the melonDS reference core, and the
checker that compares the Blood renderer with them. Test tooling, not part of the core.

A vector file holds, line by line, what each call of the renderer reads (the registers and
internal counters of an engine, palettes, OAM, its VRAM views, the 3D line, the display FIFO, the
capture unit) and what the reference produces (the engine's line, the sprite line, both screen
rows after master brightness, the VRAM that capture wrote). `scenes` also records every register
write between lines; `game` does not. The record layout is at the top of [`src/stream.h`](src/stream.h).

## Build

The reference is upstream melonDS commit `94f9bf534cdd1e8f89232607241aef6ca9f23882`. Its source
tree is only read. Needs Linux, GCC, CMake, make, zlib and Python 3; the Blood side needs
Blood 0.0.23.

```sh
cmake -S tools/render2d-vectors -B .work/r2dvec -DMELONDS_SRC=$PWD/melonDS
cmake --build .work/r2dvec -j2
```

## Use

```sh
.work/r2dvec/r2dvec scenes .work/scenes.r2v
python3 tools/render2d-vectors/run.py --work .work/r2dcheck .work/scenes.r2v
python3 tools/render2d-vectors/plants.py --work .work/plants .work/scenes.r2v
```

| Command | What it does |
|---|---|
| `r2dvec scenes OUT` | records constructed frames: every background mode, extended palettes, large bitmaps, affine wrap, mosaic, window combinations, sprite kinds and limits, blending, brightness, display and capture modes |
| `r2dvec game --rom FILE [--save FILE] [--state FILE] [--input FILE] [--warmup N] [--frames N] OUT` | records frames of a ROM you supply |
| `r2dvec replay [--rounds N] FILE` | runs the reference on its own vectors and counts instructions and cycles a frame |
| `r2dvec stats FILE` | how often a call's inputs and output equal the same call one frame earlier |
| `run.py --work DIR VECTORS...` | builds the checker and compares; `--bench N` counts instead |
| `plants.py --work DIR VECTORS...` | puts ten errors into a copy of the renderer, one at a time, and checks that the vectors catch each |

The checker prints the first differences with the scene and record, and exits with 1 if there is
any.

Recordings of a ROM contain its graphics. Keep them out of the repository.

## Limits

- The vectors hold the VRAM views as the reference flattens them. Bank mapping and keeping the
  views current are not tested.
- The reference draws a line in one step, after the change that a scene makes for it, so every
  write applies to a whole line.
- Which screen is on top, savestate serialization of the engine state and the 3D layer's
  horizontal scroll, which the 3D engine applies, are outside these calls.
- The constructed frames are random within their scene. A combination they do not draw is
  untested.
- The instruction and cycle counts need `perf_event_open`.
