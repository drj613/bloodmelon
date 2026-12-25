# vram-vectors

Test vectors for [VRAM banks](../../core/nds/vram.blood) and [their flat
views](../../core/nds/vram_views.blood) from the melonDS reference core, and the checker that
compares the Blood code with them. Test tooling, not part of the core.

A vector file holds, in order, what reaches video memory (VRAMCNT and POWCNT1 writes, reads and
writes by both CPUs, captured lines, the renderers asking for their views, savestate saves and
loads, resets) and what the reference holds after it: every value read, VRAMCNT, VRAMSTAT, the
bank mappings, the dirty bits, and hashes of the banks, palettes, OAM and the ten views. The
record layout is at the top of [`src/stream.h`](src/stream.h).

## Build

The reference is upstream melonDS commit `94f9bf534cdd1e8f89232607241aef6ca9f23882`. Its source
tree is only read. Needs Linux, GCC, CMake, make, zlib and Python 3; the Blood side needs
Blood 0.0.23.

```sh
cmake -S tools/vram-vectors -B .work/vramvec -DMELONDS_SRC=$PWD/melonDS
cmake --build .work/vramvec -j2
```

## Use

```sh
.work/vramvec/vramvec scenes .work/scenes.vrv
python3 tools/vram-vectors/run.py --work .work/vramcheck .work/scenes.vrv
python3 tools/vram-vectors/plants.py --work .work/vramplants .work/scenes.vrv
```

| Command | What it does |
|---|---|
| `vramvec scenes [--scene NAME] OUT` | records seeded sequences: `quirks`, `map`, `access`, `views`, `load`, `reset`; all of them without `--scene` |
| `vramvec game --rom FILE [--save FILE] [--state FILE] [--input FILE] [--frames N] OUT` | records the video memory traffic of a ROM you supply |
| `vramvec replay FILE` | runs the reference on its own vectors and counts instructions by kind of call |
| `run.py --work DIR VECTORS...` | builds the checker and compares; `--bench` counts instead |
| `plants.py --work DIR VECTORS...` | puts errors into a copy of the code, one at a time, and checks that the vectors catch each |

The checker prints the first differences with the scene and record, and exits with 1 if there is
any. Its last line counts the VRAMCNT values the vectors wrote, out of the 352 that the nine
registers can hold; `map` writes all of them.

Recordings of a ROM contain its graphics. Keep them out of the repository.

## Limits

- Map words that no sequence of VRAMCNT writes produces, as in a hand-edited savestate, are
  not recorded and can behave differently from the reference. A savestate loader has to refuse
  them; [`vram.blood`](../../core/nds/vram.blood) lists what the reference writes.
- The checker calls the VRAM code directly. Address decoding by the CPUs' buses, the VRAMCNT and
  VRAMSTAT registers and the core's savestate code are not tested here.
- A recording of a ROM takes the renderers' view requests from their calls, so it does not
  record whether a view was copied, only what it holds afterwards.
- The vectors say which views to ask for and when. That the Blood core asks for the same ones is
  not tested.
- The instruction counts need `perf_event_open`.
