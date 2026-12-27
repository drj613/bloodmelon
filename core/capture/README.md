# core/capture

The file a run is recorded into, and the queries over it. A capture holds, for every frame,
the emulator's frame number and clock range, the input, both screens, the audio samples
with their clocks, the bytes of declared watches and the rows of declared tables. The
package knows nothing about an emulator: it takes what it is given.

## Build

```sh
blood build --release --lto thin -o capture .   # the `capture` program
blood test
```

## Record

The writer does no I/O. It puts finished bytes in `w.out`, which the caller writes to a
file and then drops with `w.taken()`.

```blood
let setup: capture.Setup = capture.Setup.new(move identity)   // build, rom, state, options
setup.watches.push(...)        // address, pointer offsets, final offset, length, optional
setup.tables.push(...)         // name and columns, numbers or byte strings
setup.script.push(...)         // the input planned for each frame
setup.attachments.push(...)    // whole files, such as the starting state
setup.pictures = true          // false stores no screens
let w: capture.Writer = capture.Writer.new(move setup)?

// Each frame:
f.clear()
f.number = frame_counter
f.start_clock = first_clock
f.end_clock = last_clock
f.input = capture.Input { keys, touch, touch_x, touch_y, lid_closed }
f.sample(clock, period, left, right)        // each output sample
f.hop(read_at, pointer)                     // each pointer read of the next watch
f.watch(address, bytes)                     // each declared watch, in declaration order,
f.unreachable(length)                       // or this if its pointers lead nowhere
f.row(table, cpu, clock, numbers)           // each row of a table,
f.bytes(table, data)                        // then each of its byte columns
w.add(f, top, bottom)?                      // screens as XRGB8888, 256 x 192 each
write_all(file, w.out)                      // the caller's write
w.taken()

// At the end:
w.finish("")                                // or why the run stopped early
write_all(file, w.out)
w.taken()
```

`add` refuses a frame that does not fit the declarations and stores nothing of it.

`capture.open(name, map)` opens a capture from a mapped file. To run a recorded run again,
read `c.index.identity`, `c.index.script` and `c.attachment(name)`.

## Query

```
capture info FILE
capture options FILE [--from BYTE]
capture verify FILE
capture watch FILE WATCH [--from SEQ] [--to SEQ] [--field OFFSET:TYPE] [--changes] [--where OP VALUE] [--limit N]
capture rows FILE TABLE [--from SEQ] [--to SEQ] [--skip N] [--where COLUMN OP VALUE] [--limit N]
capture inputs FILE [--from SEQ] [--to SEQ] [--changes] [--limit N]
capture sprites FILE [--engine A|B] [--sprite N] [--from SEQ] [--to SEQ] [--onscreen] [--changes] [--skip N] [--limit N]
capture audio FILE [--from SEQ] [--to SEQ] [--samples] [--where OP PEAK] [--skip N] [--limit N]
capture png FILE SEQ OUT [--crop X,Y,WIDTH,HEIGHT]
capture changed FILE SEQ SEQ
capture pixel-changes FILE [--crop X,Y,WIDTH,HEIGHT] [--from SEQ] [--to SEQ] [--limit N | --count]
capture sheet FILE OUT SEQ... [--columns N] [--crop X,Y,WIDTH,HEIGHT]
capture diff FILE FILE [--ignore STREAM]... [--first]
capture wav FILE OUT [--from SEQ] [--to SEQ]
```

- `SEQ` is a position: frames are numbered from 0 in the order they were recorded. Answers
  give the position as `seq` and the emulator's frame number as `frame`.
- `--from` is the first position read. `--to` is the first position not read.
- `WATCH` is a watch's number in declaration order, as `info` lists them.
- `--where` takes `eq`, `ne`, `lt`, `le`, `gt` or `ge`, and a decimal or `0x` number.
  `--field` picks the part of a watch to compare and print as `value`: `u8` to `u64`, or
  `i8` to `i64`. A watch of more than 8 bytes needs it for `--where`.
- A frame where a watch could not be reached has `"present": false` and `path`, a pair for
  each pointer read: the address, and the pointer found there. The last pair is where the
  chain broke.
- `--changes` lists the first frame and those where the value differs from the frame
  before. With `--where` it lists the changed frames where the condition holds. The first
  frame where a condition holds is `--where ... --limit 1`.
- `rows --where` takes `cpu`, `clock` or a number column.
- `inputs` lists the buttons and the pen of each frame. See [Inputs](#inputs).
- `sprites` decodes the watches of sprite memory (OAM): the 1024 bytes at 0x07000000 are
  engine A's 128 sprites, those at 0x07000400 engine B's. See [Sprites](#sprites).
- `audio` lists each frame's sound, or each sample. See [Sound](#sound).
- `--crop` counts in the 256 x 384 picture, the top screen above the bottom one.
- `diff` compares position by position. Its streams are `frame`, `input`, `picture`,
  `audio`, `watch` and each table's name. `same` is null when nothing differs but a stream
  could not be compared. `first` gives the first frame that differs, and in it the first
  sample, watch, screen or row of each stream. `complete` and `error` say how each run
  ended. `--first` stops there and counts nothing.

Every answer is one JSON object on standard output, written as it is produced, with the
capture's path and identity in `capture`. `watch` and `rows` print at most 1000 rows,
`inputs`, `sprites`, `audio` and `pixel-changes` at most 128, unless `--limit` says otherwise.
An answer that was cut has `"cut": true` and `next`, the options that go on from there. Add them
to the end of the command, where they replace its own.

```json
{"capture":{"path":"run.cap","build":"b1","rom":"","state":"","options":""},"watch":0,
 "rows":[{"seq":0,"frame":1000,"present":true,"address":33554432,"hex":"00000000","value":0}],
 "cut":true,"next":"--from 1"}
```

Up to 2,048 bytes of run options appear as `capture.options`. For longer options the
identity gives `options_bytes` and `options_sha256`. Use `options FILE` to read the full
text for either size. Join the `text` from consecutive pages, following `next` while
`cut` is true. The offset for this command counts UTF-8 bytes, starting at zero.

A file output (`png`, `sheet`, `wav`) is written under another name and renamed once it is
whole. The program exits 0 on success, 1 when a capture or a file is at fault or `verify`
finds damage, and 2 when the command line is not understood.

The same queries are functions of the package (`watch_query`, `row_query`, `compare_query`
and the rest), so another program can offer them.

### Changes in a picture

To check when part of the display changes, give a rectangle and a range of pictures.

```sh
capture pixel-changes run.cap --crop 10,2,80,7 --from 20 --to 24
```

This compares picture 20 with 21, 21 with 22 and 22 with 23. It reads neither 19 nor 24.
The rectangle starts at column 10, row 2 and covers 80 columns and 7 rows. Omit
`--crop` to compare both screens. Row 192 starts the lower screen. `changed` gives
positions within each screen, so add 192 to the y coordinate of its `bottom` box.

Each changed pair gives one row. The later picture supplies `seq` and `frame`.
`previous_frame` identifies the earlier one. `pixels` counts a pixel once if any of
its red, green or blue values changed. The range must include at least two pictures.

`first` and `last` identify the pictures this page compared, even when none changed.
When splitting a range by hand, start the next range at the last picture of the
previous one. `frame_gaps` counts pairs whose frame numbers did not advance by one.
`complete` and `error` describe the recording. An interrupted file may contain only
a prefix of the run, even when all available pairs fit on one page.

`count` gives the number of changed pairs on this page. `compared` counts all pairs
on the page, including identical ones. With `--count`, both totals cover the entire
range and the rows are empty. With `--limit N`, at most N rows appear. If `cut` is
true, append `next` to the same command. It reads the baseline for the first pair
on the next page. Summing each count across pages gives the corresponding total.

### Inputs

```json
{"seq":12,"frame":1012,"input":168439802,"keys":["A","SELECT"],"touch":[10,10]}
```

- `input` is the stored word. [Header](#header) lists its bits. A held button is 0 there.
- `keys` names the held buttons, in bit order and as a `run` request spells them.
- `touch` is the pen's x and y, or null while the pen is up.
- `--changes` lists the first frame of the range, then each frame whose `input` differs from
  the frame before. The frame before `--from` does not count.
- `complete` and `error` say how the recording ended. If `complete` is false, the file was
  cut and the answer has only the frames before the cut.

### Sprites

```json
{"seq":12,"frame":1012,"engine":"A","sprite":3,"disabled":false,"onscreen":true,"x":120,"y":64,
 "width":32,"height":32,"tile":16,"priority":2,"mode":"normal","colors":16,"palette":4,
 "mosaic":false,"hflip":false,"vflip":true}
```

- Only watches of a fixed address count, since a pointer can lead somewhere else in each
  frame. `watches` names those that were read, and `missing` the requested sprites that no
  watch holds. The query fails if that is all of them. In a frame where its watch was not
  read, a sprite has only `"present": false`.
- Programs usually write sprite memory in V-blank, at the end of a frame, and a watch is read
  after that. Position 12 then has the sprites that the picture of position 13 shows.
- `x` is -256 to 255. `y` is 0 to 255, and an area that runs past line 255 goes on at the top
  of the screen. `width` and `height` are the sprite's own, before any doubling. The
  prohibited shape 3 counts as 8 x 8, as melonDS draws it.
- `mode` is `normal`, `semi-transparent`, `window` or `bitmap`. A bitmap sprite has `alpha`
  in place of `colors` and `palette`. An affine sprite has `affine` in place of `hflip` and
  `vflip`: its parameter `group`, whether its area is `double`, and `matrix`, which is PA to
  PD in 1/256, or null if they were not read.
- `onscreen` is true if the sprite is not disabled and its area touches the 256 x 192 screen.
  Its pixels may still be transparent, covered or switched off. `--onscreen` lists only
  these sprites and those that were not read.
- `--changes` lists the first frame, and then only the sprites that differ from the frame
  before, with only the members that differ. A member the sprite no longer has is null. With
  `--onscreen`, a sprite that comes onto the screen is listed whole, and one that leaves it
  has `"onscreen": false`.

### Sound

```json
{"seq":12,"frame":1012,"offset":6564,"samples":547,"first_clock":6722560,"last_clock":7281664,
 "period":1024,"left":[-6000,5200],"right":[-4100,4300],"peak":6000}
```

- `offset` counts the samples of the capture before this frame. The frame is `samples`
  samples from there on in the WAV file of the whole capture.
- `period` is the clocks between samples, or null if it changes inside the frame.
- `left` and `right` are the lowest and highest value of the channel, -32768 to 32767, and
  `peak` is the largest distance from 0 in either. In silence `peak` is 0 while SOUNDBIAS is
  0x200. Another bias adds a constant to every sample.
- In a frame without samples, `samples` is 0 and every member after it is null.
- `--samples` lists single samples: `index` in the frame from 0, `clock`, `period`, `left`
  and `right`. Sample 86 of position 13 is `--samples --from 13 --skip 86 --limit 1`.
- `--where` compares the peak of the frame or the sample. The silent frames are
  `--where eq 0`, and the first sample that is not 0 is `--samples --where gt 0 --limit 1`.

In both queries `--skip` leaves out the first rows, and the answers that `next` leads to are
together the uncut one.

## Guarantees

- `verify` reports any changed byte and any cut. Each block has its own CRC-32, and a query
  checks the blocks it reads.
- A file without its end chunk, as a killed writer leaves it, opens up to its last whole
  segment. Answers come from those frames, and `info` says `"complete": false`.
- The writer holds one segment of columns, a dictionary of at most 65,535 tiles and 24
  bytes for each segment written. A query holds one segment, the segment list, the planned
  inputs and, for pictures, the tile dictionary, at most 12 MiB. `changed` holds two.

## Limits

- A crash loses the frames of the segment being built, at most 64.
- 4096 watches of 1 to 4096 bytes, each with at most 255 pointer offsets. 64 tables of 1 to
  256 columns.
- One frame holds at most 64 MiB of sound, watches and rows before compression.
- A block or attachment is at most 256 MiB. A sheet holds at most 64 frames. A WAV file
  holds less than 4 GiB and one sample rate.
- Live recordings with sound store the stereo sample held just before the first recorded
  frame in the optional `audio:held` attachment. Its four bytes are the signed left and
  right samples, 16 bits each, little endian. Older files can lack this information.
- The pictures keep red, green and blue. The fourth byte of each pixel is dropped.

## File format

All integers are little-endian. `str` is a u32 length and that many bytes of UTF-8. CRC-32
is the IEEE polynomial, as in zlib. A codec byte is 0 for stored bytes, 1 for one zstd
frame.

A file is a header, the attachments, segments of up to 64 frames, and an end chunk.

### Header

`"BMCAP001"`, u32 `n`, a body of `n` bytes, then the CRC-32 of everything before it. The
body is:

- `str` build, `str` rom, `str` state, `str` options
- u8, 1 if the capture has pictures
- u32 count of watches; each u32 address, u32 offset, u32 length, u8 optional, u8 count of
  pointer offsets, that many u32
- u32 count of tables; each `str` name, u32 count of columns, each `str` name and u8, 1 for
  a byte string
- u32 count of planned inputs, each a u32 input
- u32 count of attachments; each `str` name, u8 codec, u64 length, u64 stored length, u32
  CRC-32 of the stored bytes

The attachments' stored bytes follow the header, in that order.

An input is a u32: bits 0 to 11 are the keys A, B, Select, Start, Right, Left, Up, Down, R,
L, X and Y, 0 when pressed; bit 12 is the closed lid; bit 13 the pen down; bytes 2 and 3 are
the pen's x and y.

### Segment

`"SEG1"`, u32 `n`, a directory of `n` bytes, the CRC-32 of everything from `"SEG1"`, then
the blocks in directory order. The directory is u64 position of the first frame, u32 frames,
u32 flags (bit 0: the tile dictionary is empty at the start), u32 count of blocks, and for
each block u8 kind, u8 codec, u16 table, u32 length, u32 stored length, u32 CRC-32 of the
stored bytes. A block that would be empty is left out.

A segment decodes without the ones before it, except for tiles. In the columns below,
"delta" is the value minus the previous one and "xor" the value XOR the previous one, both
starting from 0 in each segment. `F` is the segment's frames, `S` its samples, `W` the
watches and `R` a table's rows. Each column is stored whole before the next.

| Kind | Block | Contents |
|---|---|---|
| 1 | frames | u64 x F frame number, delta. u64 x F start clock minus the previous end clock. u64 x F end clock minus start clock. u32 x F input, xor. u32 x F count of samples |
| 2 | audio | u64 x S clock, delta. u32 x S period in system clocks, xor. u16 x S left, delta. u16 x S right, delta |
| 3 | watch values | F frames of all watches' bytes, each frame xor the previous one |
| 4 | watch paths | u8 x F·W present, frame by frame. u32 x F·W address, xor per watch. u8 x F·W count of pointer hops. Then per frame two u32 per hop, the address read and the pointer found, each xor the last value at the same index in the frame's list |
| 5 | table | u32 `R`. u32 x F rows per frame. u8 x R CPU (7 or 9). u64 x R clock, delta. u64 x R for each number column, xor. u32 x R length for each byte column. The byte strings, row by row |
| 6 | first column values | u32 count, then each distinct u64 of the table's first column. Left out if that column holds bytes or more than 256 values |
| 7 | screen hashes | two u64 per frame |
| 8 | tiles | the dictionary entries this segment adds, 192 bytes each: 8 rows of 8 pixels of red, green, blue |
| 9 | tile numbers | per frame 1536 u16, the top screen's 32 x 24 tiles row by row and then the bottom's. The first frame holds entry numbers, later ones xor |

The `table` field of a directory entry is the table's number for kinds 5 and 6, else 0. An
entry number counts from the first entry of the last segment with flag bit 0. A screen hash
is XXH64 with seed 0 of the screen's 768 tile hashes, each the XXH64 of the tile's 192
bytes, stored as u64.

### End chunk

`"END1"`, u32 `n`, a body of `n` bytes, the CRC-32 of everything from `"END1"`, a u64 with
the position of `"END1"`, and `"BMCE"`. The body is u64 frames, `str` why the run stopped
early, u32 count of segments, and for each u64 position in the file, u64 first frame, u32
frames, u32 flags.
