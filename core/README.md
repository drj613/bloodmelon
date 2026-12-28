# core

The emulator core, in Blood. `nds/` is the console. `geometry/`, `render2d/` and `render3d/`
are parts of the video hardware. `bloodmelon/` is a program that runs a savestate and reports
what it is asked about, and `observe/` is the library behind it. `capture/` is the [file format
for recorded runs](capture/README.md), with its writer, reader and queries, and `recorder/`
[writes a run into it](recorder/README.md). `gpu_media/` is the [format for what the 2D engines
read](gpu_media/README.md). `judged/` runs the core under the [lockstep
comparer](../tools/judge/README.md).

## bloodmelon

Loads a console, runs frames and reports values, pointer chains, lists, breakpoint hits and
writes. One request in, one JSON answer out. A console can also stay in a session, to go on
from where a run stopped. The same operations are tools over the Model Context Protocol.

```sh
cd core/bloodmelon
blood build --release --lto thin -o bloodmelon .
python3 -B test_program.py                # needs no game
```

```sh
bloodmelon run '{"state":"state.mln","rom":"game.nds","bios":"bios",
    "frames":30,"trace":{"first":"[0x02000000]+4@u32"},
    "breaks":[{"name":"irq","pc":"0xFFFF0018","capture":{"back":"lr"}}],"keep":"a.json"}'
bloodmelon query '{"run":"a.json","fields":["first"],"changes":true}'
```

`bloodmelon help` lists every operation, field and expression, with an example of each.

### Sessions

```sh
bloodmelon open   '{"session":"a","state":"state.mln","rom":"game.nds","bios":"bios"}'
bloodmelon run    '{"session":"a","frames":10,"inputs":[{"at":0,"for":2,"keys":["A"]}]}'
bloodmelon point  '{"session":"a","name":"p"}'
bloodmelon batch  '{"session":"a","point":"p","frames":10,"trace":{"x":"0x02000000@u32"},
    "variants":[{"name":"idle"},{"name":"b","inputs":[{"at":0,"keys":["B"]}]}]}'
bloodmelon branch '{"session":"a","point":"p","as":"b"}'
bloodmelon back   '{"session":"a","point":"p"}'
bloodmelon save   '{"session":"a","file":"later.mln"}'
bloodmelon close  '{"session":"a"}'
```

- A session is a process of its own with a socket, a lock and a log in `$BLOODMELON_DIR`,
  else `$XDG_RUNTIME_DIR/bloodmelon`, else `/tmp/bloodmelon-UID`. The directory must be
  closed to other users. `open` starts the process. No other program has to run first.
- Time moves only during a `run`. A session that is waiting uses no processor.
- A session takes one request at a time, in order. `stop` and `sessions` are answered during
  a run. A client that goes away ends neither the run nor the session.
- A session ends on `close`, on SIGTERM, SIGINT or SIGHUP, or after `idle` seconds without a
  request (default 1800, 0 for never). A crashed one leaves its files. The next call that
  names it, or `sessions`, removes them and says why it ended: `open` and `branch` in
  `replaced`.
- A point is a copy of the whole console in memory, about 8 MiB. `points_mb` bounds them.
- For a recording made just after reloading a state, the first scanline can
  still contain sprites prepared in a preceding frame. To reproduce that case,
  open a state without a stream, take a point before advancing, run the known
  preceding inputs, then restore with `keep_sprite_lines`. For example, after
  opening session `a` with pictures enabled, run

      bloodmelon point '{"session":"a","name":"loaded"}'
      bloodmelon run '{"session":"a","frames":12,"inputs":[{"at":0,"keys":["A"]}]}'
      bloodmelon back '{"session":"a","point":"loaded","keep_sprite_lines":true}'
      bloodmelon run '{"session":"a","frames":1,"media":{"png":"first.png"}}'

  Only the two prepared sprite lines survive the restore. The palette, 3D picture
  and the rest of the console come from the point. A normal `back` restores the
  point in full. The special restore reports `sprite_lines_from` (the preceding
  session frame) and `sprite_lines` (a digest of the pixels, object windows and
  sprite counts). Later runs carry that digest in `id` and in capture options,
  including runs from branches and points taken after this restore. A carry at
  frame zero marks the run even if the lines have no visible pixels. Save the
  preceding inputs separately. The digest identifies their effect and cannot
  replay them. A point with carried lines cannot be used as a fresh load point.
- For a standalone run from a state, `sprite_prelude` does both runs in one
  process. Give it a frame count from 1 to 100,000 and any preceding `inputs`.
  For example, this runs 12 frames, restores the state keeping the prepared
  sprite lines, then records just one frame.

      bloodmelon run '{"state":"state.mln","rom":"game.nds","bios":"bios","sprite_prelude":{"frames":12,"inputs":[{"at":0,"keys":["A"]}]},"frames":1,"record":{"file":"one.cap","pictures":true}}'

  Only the main run uses the outer inputs, pokes, checks and recording settings.
  The prelude starts from the same state and cannot use a reference stream.
  Capture options include both the preceding inputs and the resulting digest.
  Omit the result field `sprite_lines` when using the options as a new request.
- `sessions` and `points` list up to 256 entries at once. Set `limit` to request fewer.
  If `cut` is true, pass the whole `next` object to the same command. `sessions` resumes
  in name order after the last name and leaves crash reports on later pages intact.
  `points` uses an offset. Read all its pages before adding or dropping points.
- A run checks for writable output paths before it advances. A write can still fail later.
  In that case the reply gives the frame reached. Check the session before retrying.
- `save` writes a savestate that melonDS loads. It holds less than a point. It never writes
  over a file unless `replace` is true.
- `batch` runs each variant in a child of its process. A variant that fails or dies fails
  alone. When a reply has no room for every variant's result, it keeps the table and
  `more_results` counts the rest.
- `inputs` take a key or pen held for some frames, a pattern that repeats, or one entry for
  each frame.

### MCP

`bloodmelon mcp` serves the operations over stdin and stdout, in revision 2026-07-28 and in
three that begin with `initialize`: 2025-11-25, 2025-06-18 and 2024-11-05. A tool takes the
arguments of its operation and answers the same text as the command line, byte for byte.
Each message fits on one line of at most 16 MiB. An oversized line gets one error and
the server resumes at the next line. Once stdin has ended, the calls have 10 s to finish.
Then the server ends them and reports which ones stopped.

### Pictures and sound from a live run

Ask for the screen and audio hashes of each observed frame in the run itself. To
export the last frame, give a new PNG file name. The top screen sits above the
bottom one in the 256 by 384 image.

```sh
bloodmelon run '{"state":"state.mln","rom":"game.nds","bios":"bios","frames":240,
    "media":{"pictures":true,"sound":true,"png":"end.png"},"keep":"battle.json"}'
bloodmelon query '{"run":"battle.json","source":"media","fields":["top","bottom"],"changes":true}'
bloodmelon compare '{"a":"battle.json","b":"repeat.json","source":"media","fields":["audio","samples"]}'
```

Each row gives the request's zero-based frame and the console frame number.
`top` and `bottom` hash the two 256 by 192 screens in BGRA byte order.
`audio` hashes the signed 16-bit little-endian stereo pairs at 48 kHz and
`samples` counts those pairs. All three hashes use XXH64 with seed zero.

In a session opened with `"pictures":true`, read the display without advancing
the clock with `bloodmelon run '{"session":"a","frames":0,"media":{"png":"now.png"}}'`.
The picture and its hashes occupy row 0. A state load clears both screens.
The first new picture arrives when you run a frame. Sound also needs at least one frame.

A short reply includes the first rows, the last row and the number omitted.
Use `keep` for the full table, or query the file named by `kept_in` in a session.
For runs with `"hashes":true`, query or compare with `"source":"hashes"`. Each
row pairs a frame number with its console hash. A zero-frame request yields the
current console at frame 0. An incomplete hash list fails the comparison.
A query rejects a truncated table. Comparisons pair frames by their number in
the request. Each differing field reports its first difference.

To request pictures in an existing session, include `"pictures":true` when
opening it. A run can then omit pictures and ask for them again later. The
core reports an error if it cannot reconstruct a visible row.

### What the 2D engines read

`media.gpu` names a new folder. The run writes everything the 2D engines read for the sprites
of each line of each observed frame into it: OAM, OBJ VRAM, the OBJ palettes and extended
palettes, and the display registers. The folder has [seven files](gpu_media/README.md).

```sh
bloodmelon run '{"state":"state.mln","rom":"game.nds","bios":"bios","frames":600,
    "media":{"gpu":"lines"}}'
```

The reply names the folder in `gpu_media` with its frames and bytes. The run needs no pictures,
and gives the same results with a recording as without. It can also have `record`, `keep`,
pictures, sound, breaks and watches. A session or a variant of a batch can write one too.

The files grow while the run goes on. A complete recording ends with `gpu-media.json`.
The recorder removes its files on failure, or if the run stops before `from` and there
are no observed frames. In the latter case the answer omits `gpu_media`. A killed run can
leave an incomplete folder. A later PNG export or result write can fail independently
of a completed recording.

Use a new folder. Recording fails when the console sleeps, powers off before drawing
every line, draws lines out of order after a change to VCOUNT, or exceeds 128 MiB of
distinct content. A line error ends the request at the end of that frame. You can
continue the session without recording.

### Recording a run

`record` writes each observed frame of a `run` to a new file while the run goes on. The file
has the clocks, the input, every trace with its address, every hit, watched write and walk, and
if asked the screens and the sound. [core/recorder](recorder/README.md) lists its tables.

```sh
bloodmelon run '{"state":"state.mln","rom":"game.nds","bios":"bios","frames":3600,
    "trace":{"first":"[0x02000000]+4@u32"},
    "record":{"file":"battle.cap","pictures":true,"sound":true}}'
```

The answer has every count, the rows of the last frame, and `recorded` with the frames and
bytes in the file. Leave out `keep` and `max_hits` when recording. Use `inspect` to read the
earlier rows. In a session, open with `"pictures":true` before recording pictures. A clip
starts at the current console frame. Replaying a clip needs the same starting point, including
any inputs before the clip. In a batch, give each variant its own `record.file`. Use
distinct destinations for `record.file`, `keep`, `media.png` and `media.gpu` across the batch.

If a run stops inside a frame, the batch table still gives the last completed
frame's traces and walks. The capture marks its partial frame. When the run
finishes a frame and its last marker disagrees with a reference stream, that
frame is complete and the error identifies the differing record. Set
`BLOODMELON_REFCORE` to the hooks build of `refcore` to include the two-frame
regression test in `test_program.py`.

### Reading a capture

`inspect` runs a [capture query](capture/README.md) on a file. Give the command and
its arguments as separate strings, including numbers. For example, these calls show
the syntax, list the watches, read the first five changes to watch zero, and list the
sprites engine A has on the screen at position 600.

```sh
bloodmelon inspect '{"command":["help"]}'
bloodmelon inspect '{"command":["info","battle.cap"]}'
bloodmelon inspect '{"command":["watch","battle.cap","0","--changes","--limit","5"]}'
bloodmelon inspect '{"command":["sprites","battle.cap","--engine","A","--onscreen","--from","600","--to","601"]}'
```

The answer is in `result`. When `cut` is true, `next` gives the options to resume.
A query over the reply limit fails. Use a smaller range or ask for fewer rows.
If `verify` finds damage it fails and still returns the number of intact frames
and the fault. Exports need a new output path.

### Comparing arrays across frames

Use `compare_arrays` to measure how long it takes a copy to catch up to its source.
Include both ranges as `@hex:N` traces in one kept run. They must have the same byte count.

```sh
bloodmelon run '{"state":"state.mln","rom":"game.nds","bios":"bios","frames":120,
    "trace":{"src":"0x02000000@hex:64","dst":"0x02000100@hex:64"},"keep":"arrays.json"}'
bloodmelon compare_arrays '{"run":"arrays.json","field_a":"src","field_b":"dst",
    "stride":8,"bytes":6,"lags":[0,1,2]}'
```

This compares the first six bytes of each eight-byte entry. For each lag `d` it compares
`dst[t]` with `src[t-d]` at the same entry number. The default stride is one byte. Omitting
`bytes` compares whole entries. Choose up to 32 distinct lags. The default is `[0,1]`.

`frames` selects an inclusive range. Set `skip_lag_frames` to true to first remove frames
where the game read no keys. Offsets count the remaining frames. The comparison starts
after the largest lag and always needs an earlier frame to detect changes. All lags share
the same denominator, `compared`, which counts entries across target frames.

Each lag reports `matched` and `percent` over all those entries. `changed` counts source
entries that differ from the preceding selected frame. Within that subset,
`changed_matched` counts matches for the lag and `changed_only` counts matches unique
to that lag. `changed_unmatched` counts entries that match none of the requested lags.
Use the unique counts when most entries stay still.

### Answers

A request is checked whole before anything runs. An unknown argument is an error. A failure
is `{"ok":false,"error":{"code","message","next"}}` with exit status 1. A run that fails after
its console has loaded also answers with what it observed until then. A run's answer carries
hashes of the program, the BIOS, the ROM, the save and the savestate.
When a restore kept the two prepared sprite lines, `id.sprite_lines` also holds
their XXH64 digest. Query and comparison answers preserve it.

A reply holds at most 48000 bytes. Long lists are cut and say how many entries are left out.
When that is not enough the reply has `"cut":true`, the start of the answer, its error and
what it says of the session. For a recording, use `inspect` on `recorded.file`. For other
session runs, a cut reply names the full result in `kept_in` unless you gave `keep`.

Observing changes nothing: a read takes no bus clocks and makes no address-cache entry, a
hardware register is never read, and breaks and watches leave every clock as it was. A
break's `write` takes no clocks either, and changes the run only through what it writes.
Hits and watched writes past `max_hits` are counted. A run keeps at most 64 MiB of results
and stops with `"stopped":"memory"` when it reaches that; `from` goes on from there.

### Known limits

- If the 3D inputs a later display capture needs are gone, the run ends with
  `picture_unavailable`. Asking for pictures from the start avoids this.
- Cancelling an MCP call that runs a session does not stop the run. Call `stop`.
- A variant of a batch with its own `state`, `rom`, `save`, `bios` or `stream` loads a new
  console. The other files are the batch's or the session's. A recording belongs to one
  savestate: a variant with its own `state` does not take the batch's `stream`, and no
  variant takes the session's.
- One session holds one console.
- While a CPU has a break, its loop looks up every instruction. On one game scene a frame
  takes 3% more host instructions with a break on the ARM9 and 0.2% more with one on the
  ARM7, and each hit about 700 to 900 more.
- A CPU has at most 128 break addresses.
- A watch's address is worked out once, when the run starts. No watch lists a poke or a
  break's write.
- A break's write does not change the instruction at its `pc` or the next one, which are
  already fetched.
- A watch on video memory is by address: a write through another mapping of the same bank
  is not seen.
- A watch does not see the writes of display capture and of the Wi-Fi unit.
- A watch lists a write before the bus takes it, so it also lists one that the hardware drops,
  such as an ARM9 byte store to video memory.

## judged

Build the test adapter in `core/judged` with `blood build --release --lto thin -o judged .`.
It reads the same savestate and input as a hooks build of `refcore`, without a device
recording. Both programs implement the [comparison protocol](../tools/judge/PROTOCOL.md).
Use the same `bios9.bin` and `bios7.bin` as the reference in `BIOSDIR`.

```sh
judge compare --a ./refcore --b ./judged --rom game.nds --save game.sav --state s.mln \
    --input keys.txt --frames 600 --b-arg --bios --b-arg BIOSDIR
```

`judge bisect` takes the same arguments. At the first differing frame it can compare
instruction records and the event log, including IRQ entry, DMA starts, scheduler
callbacks and register writes. `judged run --final-state FILE` saves the last state.
The adapter follows `refcore` when saving and clears the three padding bytes of each
3D command queue entry. Normal agent saves preserve untouched padding from a load.
Display capture writes directly to VRAM, including on frames the host skips.

For `judged run --hash`, `none` selects only the frame and timing columns. The
`all` shorthand leaves out the three most expensive groups. To include them,
use `--hash all,state,events,insns`. A state save can affect reuse of identical
pictures. Compare once without `state` as well.

`judged dumpstate --at 0` writes the contents of the console before frame 0.
`judged trace` requires `--unit frame` and records frames from `--from` up to
but excluding `--to`. If `--frames` runs out, the recorded prefix is still
available and the command exits with status 3.

## nds

Both CPUs of the DS, their memories (main RAM, shared and ARM7 WRAM, ITCM, DTCM, BIOS), the
video memory (VRAM banks A to I with `VRAMCNT`, the palettes and OAM), CP15 with the
protection unit, the access timing tables, the main loop with its event list, interrupts,
halt and sleep, the timers, the DMA channels, IPC, the divider and square root, the keys and
the pen, the system control registers, the timing of the LCD, the registers and counters of
the 2D engines and the display FIFO, the 3D engine's command FIFOs, geometry engine,
registers and rasteriser, the sound unit with its mixer, the cartridge slot with a retail
cartridge and its save memory or with a homebrew cartridge, slot 2 with nothing in it, the
SPI bus with power management, the firmware flash, the touch screen controller and the
microphone, the real-time clock, and the Wi-Fi unit with its built-in access point. The
behaviour is that of melonDS 94f9bf5, its bugs included.

The 2D engines, the rasteriser and the output stage draw, for a console that asks for
[pictures](#pictures). Any console draws the lines that a program captures into video memory.

A run can be held against the reference. [tools/refcore](../tools/refcore/README.md) writes a
[boundary stream](../tools/refcore/STREAM.md) with every call between the CPUs, the loop and
the devices, and each call the core makes must be the next record of it.

### Build

Needs Blood 0.0.23 on Linux x86-64.

```sh
cd core/nds
blood build --release --lto thin -o nds .
blood test
```

Two files are written by `gen.py` from the instruction table of melonDS and are never edited:
`gen_dispatch.blood` (which function runs each opcode) and `gen_forms.blood` (one function for
each handler and CPU). Everything else is written by hand.

`checked.blood` holds `CHECKED`. With `false` the core records no calls and reads no stream.
`./unchecked.sh OUT` builds it that way from a copy of `core/`.

```sh
./gen.py path/to/melonDS/src/ARM_InstrTable.h           # write them
./gen.py path/to/melonDS/src/ARM_InstrTable.h --check   # fail if they differ
```

### State

| Where | What |
|---|---|
| `Sys.guest` | Console state outside the CPUs and the arena: protection runs, the loop, the event list, and the registers and buffers of every device |
| `Sys.derived` | Translation cache, TCM placement, ARM7 code times |
| `Sys.host` | Hooks, write watches, trace switch and hashes, instruction counts, the stream, the audio output, the Wi-Fi frame queues, the ROM, the save and firmware ranges to write, the picture block of a console that draws and the rasteriser's buffers of one that draws or has needed them |
| `Cpu` (one per CPU) | Registers, banks, pipeline, fetch state and working copies of its lines |
| `Arena` | One array `b` with every RAM and per-page table, and beside it the flat views of VRAM that the renderers read. Mapped by the host |

A snapshot is `Sys.guest`, both `Cpu`s, the regions of `b` the guest writes, the views and,
unless they are stale, the picture block and the rasteriser's buffers. `rederive` rebuilds the
derived state. It cannot rebuild a view: what one holds depends on when it was last looked at.
`take_snapshot` and `restore_snapshot` copy a snapshot. `save_state` and `load_state` write and
read melonDS savestates. A savestate leaves out part of `Sys.guest`, such as the divider's
operands and the audio resampler, and also the views, the rasteriser's buffers and the
framebuffers, which a load zeroes.

A `Sys` is 1.5 MiB. A dev build builds one through temporaries that pass the default 8 MiB
stack, so a program that builds one raises its stack limit first.

### Pictures

`draw_pictures` gives a console a picture block, before the boot or the load. From then on a
frame is drawn unless `sys.host.draw` is false when it starts. A frame that is not drawn
makes no pixel but those a program captures, and leaves the same state, savestate and calls
as one that is. Its 3D picture is made for the first line, shown or captured, that needs it
(see [Known limits](#known-limits)), or at line 215 if it has a shadow mask, whose stencil
later pictures read.

Sleep mode can cut a frame in two. The rest of it is drawn if its start was. A savestate does
not hold that, so after a load `sys.host.draw` at the wake-up decides.

`finished_picture` gives the last finished frame: the top screen and then the bottom one,
256 x 192 pixels each, `0xFFRRGGBB`, or 0 where nothing has been drawn. It refuses, and names
the row, when a frame that was not drawn left a row of it. The console keeps two framebuffers
and draws into them in turn, so a line that VCOUNT skips shows what the frame two back left
there, and the picture of a drawn frame can still be refused for that row.

A snapshot holds both framebuffers unless a row was left by a frame that was not drawn. A
load and a reset fill both with zeros, as a new process has them, and so does turning the
power off.

### How a console starts

A console starts from a melonDS savestate or from a ROM. From a ROM it is reset and then
direct booted, as melonDS does it (`NDS::Reset` and `NDS::SetupDirectBoot`):

- `console_reset` gives the console of a new process: the RAMs, TCMs, VRAM, palettes and OAM
  are zero and every register has its reset value. melonDS's own reset keeps some registers,
  among them the operands of the divider and the square root.
- `direct_boot` copies the header and the two programs of the cartridge in slot 1 into RAM,
  writes what the firmware would leave in main RAM and in the registers, and starts both CPUs at
  the header's entry addresses. The firmware is not run, so a ROM is needed.

The host puts the BIOS images and the firmware image in the arena and inserts the cartridge
first. A generated ARM9 BIOS gets the logo of the ROM's header. The ROM is not copied: the
cartridge reads the host's mapping.

A ROM is refused, with the header field named, when a program starts below 0x200 or ends past
the end of the image (the file padded to a power of two), when the 2 KiB secure area runs past
that end, or when the last word of a program does. In the last two cases melonDS reads past its
buffer. Load and entry addresses are taken as melonDS takes them.

### Use

```
nds replay STATE STREAM FRAMES BIOSDIR [OPTION...]
nds bench  STATE STREAM FRAMES BIOSDIR [OPTION...]
nds follow STATE STREAM BIOSDIR [OPTION...]
nds dumpstate --rom FILE --bios BIOSDIR --input SCRIPT --at FRAMES --dir DIR
```

`STATE` is a melonDS savestate (version 14, gzipped or not) or the word `boot`, which starts
the program of the ROM given with `--rom`. `STREAM` is the reference's stream from that start,
and `BIOSDIR` holds the `bios9.bin` and `bios7.bin` the reference used.
[freebios.sh](../tools/testroms/freebios.sh) writes the images built into melonDS, which refcore
uses. Make the stream and the expected hashes with a hooks build of refcore:

```sh
refcore run --rom ROM --state S --frames 60 --stream STREAM --hash all,insns --out REF.tsv
nds replay S STREAM 60 BIOSDIR --rom ROM > OURS.tsv
```

For a start from the ROM, leave `--state` out of the first command and give `boot` as `S` in
the second.

`replay` prints one line a frame under the column names of `refcore run --hash`: registers,
timestamps, hashes of the RAMs, VRAM, the palettes and OAM, and a hash of every instruction
run. It exits with a message at the first record the core does not make as the stream has it.
A `STREAM` of `-` is read from standard input, so a long run needs no file:

```sh
refcore run --rom ROM --state S --frames 600 --stream /dev/fd/3 3>&1 >/dev/null |
    nds replay S - 600 BIOSDIR > OURS.tsv
```

`bench` runs without the trace and prints totals from the hardware counters; they include
the reading of the stream. `follow` makes the calls of a stream that no main loop produced,
as `refcore quirks` writes them.

`dumpstate` needs no stream. It boots the ROM, runs `FRAMES` frames under an [input
script](../tools/refcore/README.md#input-script) and writes VRAM bank A and a savestate to
`DIR/vram_a.bin` and `DIR/state.mln`, the names `refcore dumpstate` gives them. `DIR` must exist.

`replay` draws every frame unless `--draw` says otherwise, and `follow` draws every one.
Both end by writing to stderr how many lines of the stream's picture records they checked
and how many they passed over, for each engine: composed lines, screen rows that show the
engine, and sprite lines. A screen row that a frame that was not drawn left is passed over.

The programs start the console as refcore does: with the firmware melonDS generates, its
default user settings, and the clock at 2000-01-01 00:00:00, also after a boot. They read no
firmware file. A savestate does not hold the firmware image; a snapshot does. After a write of
the guest or a snapshot restore, `firmware_take_dirty` gives the range of the image to write
back.

A run that uses the cartridge needs its ROM, named by `--rom`. The file is mapped read only.
Without it a savestate still loads, and the first access of the cartridge in the state stops
the run. With it, a savestate of another cartridge, or of none, is refused. `--save` names
the save memory the cartridge holds when it goes in. A savestate replaces it. The core writes
no file: after a load, a snapshot restore or a write of the guest it lists the ranges of save
memory in `sys.host.cart.saved`, for a host to write to its save file.

`follow` takes `--rom` and `--save`, `bench` also `--hooks`, `--rederive` and `--draw`, and
`replay` all options.

| Option | Meaning |
|---|---|
| `--rom FILE` | The ROM of the cartridge in slot 1 |
| `--save FILE` | Its save memory at insertion |
| `--no-trace` | Run without the instruction trace; its columns then count nothing |
| `--hooks FILE` | Hook the addresses in `FILE`, lines of `x CPU HEXADDR` (CPU 9 or 7) |
| `--print-hits` | Print the registers at every stop on stderr |
| `--churn SEED` | Add and remove hooks at every stop |
| `--pause SEED` | Stop at random places and resume |
| `--rederive N` | Rebuild all derived state after about one slice in `N` |
| `--final-state FILE` | After the last frame, write the console as a savestate |
| `--draw WHICH` | The frames to draw: `all` (`replay`'s default), `skip` (none), a number that seeds a random choice for each, or `none` for a console with no picture block (`bench`'s default) |
| `--picture FILE` | After the last frame, write its picture: 393216 bytes, 4 a pixel, blue first |

### The loop

`run` returns at each frame end and at the stops of `Stopped`: a hook, a system time
(`host.until`), a pause (`host.pause`, or `host.pause_in` counting down instructions and turn
ends), or an error. It keeps its place in `Guest.conductor`, so a stop may come anywhere,
inside a CPU's turn included, and the next call goes on as if there had been none.

`touch_screen` and `release_screen` move the pen. A state load lifts it and puts it at (0, 0).
melonDS keeps the position over a load, and has an uninitialized one in a new process.

When the guest turns the power off, both screens go black, the sound output clears and
the microphone closes. The slice finishes and the frame ends. `powered_off` is true from then on,
and every `run` returns a frame of 263 lines at once, with no time passed, as `RunFrame` does.
A host that runs to `host.until` checks `powered_off`, since that time never comes. A state load
or an earlier snapshot turns the console on.

### Audio

The mixer's output goes into `sys.host.audio` as 48000 Hz stereo. `sound_read_output` takes
it from there. The buffer holds 2047 frames, and a full one drops its oldest. With
`sys.host.audio.on = false` there is no resampling and no output; registers, memory accesses,
event times, mixed samples and savestate fields are the same. With `sys.host.log_mixes` each
mixed sample also goes into `sys.host.mix_log` with its clock and period, and the host empties
that list.

### Wi-Fi

The unit's frames pass through `sys.host.wifi_link` (`wifi_link.blood`). A host sets
`connected`, takes `sent` between runs and pushes what arrives. A console with `connected`
false drops what its unit sends before it is copied, and receives only what its access point
sends. A state load or a console reset empties the queues; a load whose POWCNT2 then switches
the unit on or off puts that signal in `sent`.

### Execute hooks

`run_cpu` returns true before the instruction at a hooked address runs, with the address in
`hooks[num].stop_pc`, and the next call resumes it. It stops the same way, with `pause_hit`
set, when `pause_in` runs out inside a turn. `set_pc` and `load_state` forget the stop,
so a hook on the new instruction stops again. A CPU with no hooks, no trace and no pending pause
runs a loop that looks none of them up.

### Write watches

`add_watch` watches bytes of the memory a CPU reaches. Each write of a CPU, a DMA channel or
sound capture into them is added to `host.watches.hits` with the writer, the instruction's
address, the value, the old value and both clocks, and `run` pauses at the next phase
boundary. The translation cache never holds a watched page. Without a watch the only cost is
a test of one length on each write that misses the cache, each DMA run and each sound capture
write.

### Checks

| Command | What it shows |
|---|---|
| `nds replay` against `refcore run --hash` | Frames of a real program match the reference, call for call, from a savestate or from the ROM |
| `nds follow` on the streams of `refcore quirks` | Nine of the ten rare scheduler cases. It cannot make the sleeping pass of `sleep` |
| `nds follow` on the streams of `refcore cases` | DMA and timer cases match, call for call |
| [tools/cart-vectors](../tools/cart-vectors/README.md) | The cartridge slot matches the reference's, call for call, with the save memory and the state |
| `nds replay --pause SEED` | Stopping and resuming changes nothing |
| `blood test` | Direct boot of two ROMs, stops, savestates, snapshots, the loop's scheduling rules, and the places of the sound unit, the cartridge slots and the chips on the serial ports in the console; the Wi-Fi unit's savestate load and host queues |
| `blood test` in `observe/` | Requests, answers and queries, and that an observed run changes nothing, on a program the test makes |
| `blood test` in `recorder/` | Every part of a recorded frame reads back, and a write that fails, a frame that does not fit and a run that stops inside a frame each leave a file that reads and says so. What the 2D engines read is recorded at the right line, changes nothing in the run, and leaves no folder when it fails |
| `blood test` in `gpu_media/` | The files are those of the melonDS build the format comes from, byte for byte, on a GPU the test makes up, and the reader finds a planted error in each |
| [tools/spu-vectors](../tools/spu-vectors/README.md) | The sound unit matches the reference's, call for call and sample for sample |
| [tools/spi-rtc-vectors](../tools/spi-rtc-vectors/README.md) | The SPI bus, its chips, the microphone and the clock match the reference's |
| [tools/wifi-vectors](../tools/wifi-vectors/README.md) | The Wi-Fi unit matches the reference's, call for call, with the frames it sends and its state |
| `../../tools/io-vectors/gate.sh WORK REF` | [IPC, the divider and root, the keys and the I/O registers](../tools/io-vectors/README.md) match on constructed accesses |
| `nds vectors FILE` | Single instructions match, on the vectors of [tools/cpufuzz](../tools/cpufuzz/README.md) |
| `../../tools/testroms/run.sh --emu ./nds --bios BIOSDIR --roms DIR` | [Hardware test ROMs](../tools/testroms/README.md) give the reference's results, its three failures included, without a stream |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --all` | [Programs that change the memory map while they run](../tools/testroms/remap/README.md) match |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --suite ../../tools/testroms/mainloop` | [Programs for the main loop](../tools/testroms/mainloop/README.md) match |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --suite ../../tools/testroms/vram` | [Programs for video memory](../tools/testroms/vram/README.md) match |
| `../../tools/testroms/gpu2d/check.py --ref REFCORE --core ./nds` | [Programs for the 2D engines](../tools/testroms/gpu2d/README.md) match, call for call, line for line, section for section and picture for picture |
| `../../tools/testroms/capture/check.py --ref REFCORE --core ./nds` | [Programs for display capture](../tools/testroms/capture/README.md) match, with every frame drawn, with some and with none |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --suite ../../tools/testroms/geometry` | [Programs for the 3D engine](../tools/testroms/geometry/README.md) match |
| `./smc.py REF ./nds --random 400 [--hooks]` | Self-modifying programs match, with and without hooks |
| `nds tlbtest SEED OPS` | The translation cache, one-step block transfers and fast jumps agree with the slow paths |
| `nds putest SEED N` | The protection maps and page times after each change, one hash a line |
| `../../prototypes/cpu-core/hooktest.sh ./nds CASES DIR` | Every stop is a traced instruction, with its registers |

`REF` for `smc.py` is built by `../../prototypes/cpu-tight/make.py DIR --lean none`. The
`putest` lines are compared with those of a build that keeps the maps the way melonDS does:
`../../prototypes/cpu-paths/variants.py DIR tlb arena usertag inlineslow block jumpfast cyc7 putest`.

### Known limits

- An aborted `LDR`, `LDRB` or `SWP` leaves its register alone, and an aborted `LDR` to the PC does
  not jump. melonDS uses an uninitialised variable there.
- A 3D picture that a frame not drawn left out is made when a line shown or captured first
  needs it. Where its inputs are gone (3D rendering powered off since, line 215 skipped by a
  `VCOUNT` write) or the stencil may differ from the reference's (a shadow mask without
  antialiasing after a picture that was never made), the run stops and names the reason. A
  run that draws every frame never does.
- No host here links two consoles over Wi-Fi or carries the network behind the access point.
- The sound unit has no interpolation, no 10-bit output and no output rate but 48000 Hz (see
  [its other limits](../tools/spu-vectors/README.md#known-limits)). The microphone hears silence.
- The SPI bus and the clock are those of the DS, not the DSi (see
  [their other limits](../tools/spi-rtc-vectors/README.md#known-limits)).
- A request for GBA mode ends the run with an error.
- A ROM that needs an R4, NAND save, infrared or Bluetooth cartridge is refused, as is a
  DSi-enhanced one. A homebrew cartridge has no SD card and gets no DLDI patch. A savestate of a
  homebrew cartridge loads and saves without a ROM.
- The firmware is not run: a console cannot start without a ROM.
- melonDS marks a savestate as "game running" when the ARM9 jumps to the entry address of the
  header, at any time. The core checks for it at direct boot only.
- A savestate with a slot-2 cartridge (`GBCS`) is refused.
- A savestate holding a value this core would trap on, such as a timer shift of 3, or VRAM maps
  that VRAMCNT does not give, is refused; melonDS loads it.
- A savestate holds 16 MiB of main RAM and the console has 4 MiB: a load skips the rest and a
  save writes zeros.
- A load does not check that the firmware in the file is the one the host uses.
- When the ARM9 takes an exception whose vector it may not execute, melonDS stops the
  emulator. Here the run ends with an error.
