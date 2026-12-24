# framelog: a capture file written while the emulator runs

A prototype of one file that holds, frame by frame, the pictures, audio, memory watches and
traced calls of a run. It is written as the run goes, hashed and checked on the way, kept in
bounded memory, and queried without unpacking. It is fed by a synthetic generator here;
it is not yet connected to an emulator core.

```sh
export BLOOD_QUERY_V2_COLD=1             # Blood 0.0.22; a normal build can link stale code
blood build --release cli -o framelog
blood test framelog                      # every flipped byte and every length, small files

./framelog synth run.bmfl 100000         # generated frames; prints cost and memory
./framelog info run.bmfl
./framelog frame run.bmfl 99999
./framelog watch run.bmfl 0 50000 50100  # watch 0 over a range of frames
./framelog rows run.bmfl calls 0 100000 33619968   # every call to one address
./framelog audio run.bmfl 0 60 out.pcm
./framelog png run.bmfl 50001 out.png
./framelog diff a.bmfl b.bmfl            # first differing frame; compare reads it all
./framelog verify run.bmfl
```

Every answer is one JSON object. `seq` is a frame's position in the file and `frame` the
emulator's counter. A failed command prints one line and exits 1; `verify`
also exits 1 when the file is damaged or cut short. Linux only (the meter
uses `perf_event_open`).

## What is in the file

- A header with the picture size, watch and table declarations and any whole attachments,
  such as a starting state.
- Segments of 64 frames. Each has a directory of blocks, one per column group, each
  compressed and checksummed on its own: frame metadata, audio, watch values (stored as the
  change from the previous frame), tables, one hash per screen per frame, and pictures.
- An end block with an index of the segments, the run's status and the problems noticed
  while writing (a skipped frame, an audio gap, a sample outside its frame).

Pictures are stored in one of three ways, chosen when the file is made:

| Mode | Stores |
|---|---|
| `tiles` (default) | each distinct 8×8 tile once per 8 segments, and a tile number per position per frame |
| `delta` | each frame XORed with the one before, whole at the start of a segment |
| `none` | no pictures |

Every byte is either compared with a constant or covered by a CRC-32. A file cut short, or
left by a killed process, reads up to its last whole segment; the frames of the segment in
progress (at most 63) are lost. A reader can query a file that is still being written, up to
that same point.

## Library

`Writer` does no I/O: `add` takes a `FrameData` and appends finished bytes to `w.out`, which
the caller writes and then clears with `taken()`. So the emulator thread can hand the bytes
to any file, pipe or thread.

For each frame a caller supplies the emulator's frame counter and tick range, the input, the
audio samples with their ticks, the watched bytes with the addresses they were read from,
the table rows, and, unless the mode is `none`, both screens as XRGB pixels. The writer
keeps what it needs from the previous frame itself.

`open`, `verify`, `SegData`, `Pictures`, `watch_range`, `table_rows`, `compare` and
`png_rgb` read. They take the file as a byte slice, so a memory-mapped file needs no copy;
the resident size then includes the mapped pages a query touched.

## Limits

- Writing is single-threaded.
- Blood's zstd has one level. Recompressing the same blocks with a stronger level would
  shrink picture blocks by about half.
- Audio is stored as sample differences under zstd; a real audio coder would do better.
- Query results are collected before they are printed, so a query for every frame of a long
  run holds its whole answer in memory.
