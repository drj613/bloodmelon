# geometry-vectors

Test vectors for [the geometry engine](../../core/geometry) from the melonDS reference core,
and the checker that compares the Blood engine with them. Test tooling, not part of the core.

A vector file starts with the state of the engine. Then, for every command, FinishWork and
VBlank, it holds what was run, the cycle counters after it and a hash of the state, and at
VBlank the polygon and vertex lists in full.

## Build

The reference is upstream melonDS commit `94f9bf534cdd1e8f89232607241aef6ca9f23882`. Its
source tree is only read: the build copies it and applies
[patches/0001-geometry-hooks.patch](patches/0001-geometry-hooks.patch), which adds the
recording hooks and keeps the reference running where its C++ is undefined. Needs Linux,
GCC, CMake, make, git, zlib and Python 3; the Blood side needs Blood 0.0.22.

## Use

```sh
python3 tools/geometry-vectors/gate.py --work .work/geometry --melonds melonDS
```

`gate.py` builds the recorder `g3dvec`, draws the constructed vectors, compares, plants
errors, runs [blood-check](../blood-check) and counts speed against the reference. It exits
with 1 if any of the first four fails. The first build of the reference core takes a few
minutes.

| Command | What it does |
|---|---|
| `g3dvec gen [--files N] [--seed S] OUT` | writes N files (36 by default) of constructed command streams to `OUT.<n>.g3d` |
| `g3dvec dump --rom R [--save S] [--state T] [--input I] [--skip N] --frames N OUT` | records N frames of a ROM you supply |
| `g3dvec bench [--repeat N] FILE...` | instructions and cycles of the commands in the reference |
| `run.py --work DIR VECTORS...` | builds the checker and compares |
| `run.py --work DIR --bench N --reference G3DVEC VECTORS...` | counts both engines in turn N times |
| `plant.py --work DIR VECTORS...` | puts eleven errors into a copy of the engine, one at a time, and checks that the vectors catch each |

The checker prints the first difference of each file with the record, command and value, and
exits with 1 if there is any.

Recordings of a ROM contain its graphics. Keep them out of the repository.

## What the constructed vectors cover

Every command and undefined command bytes, in every matrix mode; stacks past both ends;
all polygon and vertex formats; clipping at all six planes, strips included; culling, lines,
one-dot polygons, W of 0, tiny and above 24 bits; four lights, the shininess table and the
three texture matrix modes; box, position and vector tests; full vertex and polygon RAM;
reset; commands with parameters interrupted by others; and the writes other code makes to
the engine between commands.

Outside the vectors:

- streams that reach undefined C++ are drawn again, so nothing checks the engine there;
- the FIFO, timing against the CPUs, DMA and interrupts belong to the caller of the package;
- `vblank` with the geometry engine off is the caller's to skip.

## File format

32-bit little-endian words. The bytes `G3DVEC1` and a zero, then records, each a kind word
and its payload:

| Kind | Record | Payload |
|---|---|---|
| 1 | snapshot | number of words, then the state |
| 2 | command | command, parameter, expected |
| 3 | write by other code | field, value (fields: cycle count, `GXSTAT`, `DISP3DCNT`, one-dot depth, projection and texture stack pointers, queued push/pop and test entries, render count) |
| 4 | FinishWork | cycles, expected |
| 5 | VBlank | rendering on, expected, render count and list, vertex count and vertices, polygon count and polygons, state hash |
| 6 | read of the clip matrix | expected |
| 7 | power on | none; the snapshot that follows is of a console just switched on |
| 8 | reset | expected, state hash |

Expected is 17 words after the record ran: cycle count, vertex, normal and polygon pipeline,
vertex slot counter and free slots, `GXSTAT`, vertex, polygon and opaque polygon counts, RAM
bank, flush request, and FNV-1a hashes of the matrices, the stacks, the vertex attributes and
lighting, the polygon assembly, and the vertices and polygons the record added.

The state is, in order: the first 12 words above, matrices, stacks, attributes, assembly,
12288 vertices of 17 words, 4096 polygons of 48 words, the 2048 render list entries and the
render count. [src/vectors.cpp](src/vectors.cpp) gives the order inside each group.
