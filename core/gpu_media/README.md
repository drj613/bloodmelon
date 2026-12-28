# core/gpu_media

Everything the 2D engines read to put sprites on each line of a run: OAM, OBJ VRAM, the OBJ
palettes and extended palettes, and the display registers. A reader can draw any line's sprites
again from it. The same bytes are stored once, so a long run stays small.

`bloodmelon run` writes a recording for a request with [`media.gpu`](../README.md#what-the-2d-engines-read).
[core/recorder](../recorder/README.md) takes the lines from the console. This package has the
format, a writer that is handed the lines, and a reader. It depends on no other package.

```sh
blood test          # needs no game
```

## The files

A recording is a folder of seven files. The tables are tab-separated text under a line of
column names. Numbers are decimal, the CRC-32s included. Registers are bytes in hexadecimal.

| File | Content |
|---|---|
| `gpu-media.json` | The version and the sizes of the format, and the number of frames |
| `gpu-blobs.bin` | Every distinct content, one after the other |
| `gpu-blobs.tsv` | `blob`, `kind`, `offset`, `length`, `crc32` |
| `gpu-vram-sets.tsv` | `set`, `engine`, `pages`: the blob of each 1 KiB page of an engine's OBJ VRAM, 256 for engine A (0) and 128 for engine B (1) |
| `gpu-spans.tsv` | `sequence`, `nds_frame`, `engine`, `stream`, `first_line`, `last_line`, `observed`, `oam`, `vram_set`, `pal`, `extpal`, `regs_hex`: lines in a row that read the same |
| `gpu-post.bin` | 4 KiB a frame: OAM, then palette RAM, as the frame left them |
| `gpu-frames.tsv` | `sequence`, `nds_frame`, `post_crc32`, `post_regs_hex`, one row a frame |

`sequence` counts the recorded frames from 0. `nds_frame` is the console's own frame counter.
A blob is of kind `oam` (1,024 bytes, one engine's half), `pal` (512), `extpal` (8,192) or
`page` (1,024).

An engine reads a line in two parts, each with rows of its own. The `obj` stream has what it
read to draw the line's sprites, which it does one line ahead. The `compose` stream has what it
read to put the line together. The sprites of line 0 are drawn at the end of the frame before,
so the first frame of a recording has a row for them with `observed` 0 and no content.

All files but the first only grow while a run goes on. `gpu-media.json` is written last. A
folder without it is not a recording.

## Registers

Little-endian. Bytes that are not listed are 0.

| Offset in an `obj` row | Value |
|---|---|
| 0 to 3 | DISPCNT |
| 4 | Whether sprites are on |
| 5 | Whether the engine is on |
| 8 to 11 | How many lines above this one the sprite mosaic takes its line from |

| Offset in a `compose` row | Value |
|---|---|
| 0 to 3 | DISPCNT |
| 4 | The layers that are on |
| 5 | Forced blank |
| 6 | Whether the engine is on |
| 7 | Whether the screens are swapped |
| 8, 10 | BLDCNT, BLDALPHA |
| 12, 13, 14 | EVA, EVB, EVY |
| 15, 28 | Windows 0 and 1 as the line starts. Bit 0 says the line is inside |
| 16 to 19, 20 to 23 | Edges of window 0 and window 1 |
| 24 to 27 | Layers and effects inside window 0, window 1, outside, and in the OBJ window |
| 29, 30 | Sprite mosaic size less 1, across and down |
| 32 | MASTER_BRIGHT |

| Offset after a frame | Value |
|---|---|
| 0 to 8 | VRAMCNT of banks A to I |
| 9 | Whether the screens are swapped |
| 10, 14 | DISPCNT of engine A and engine B |

## Use

```blood
let r: gpu_media.Recorder = gpu_media.Recorder.new()
r.sprites(engine, line, oam, vram, registers)?             // line 0 is that of the next frame
r.compose(engine, line, palette, ext_palette, registers)?
r.end_frame(nds_frame, oam, palette, registers)?
let more: Vec<Vec<u8>> = r.taken()                         // append to FILES[1] and on
let last: str = r.description()                            // FILES[0], at the end

let read: gpu_media.Recording = gpu_media.Recording.new(gpu_media.read_folder(folder)?)?
```

Lines have to come in order and every frame needs all 192. A recording holds at most 128 MiB of
distinct content, which stays in memory to compare new content with. The reader accepts a row
only if the writer would write it for the same content, so a wrong number, checksum or line is
an error that names the file and the row. So is a blob or a VRAM set that comes twice, and so are
lines split over two rows that read the same. A blob or a set that no row names is not an error:
the sprites of line 0 after the last frame are read, but have no row.
