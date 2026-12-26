# The boundary stream

One ordered list of the calls between the CPUs, the scheduler and the devices
of the reference core. A core that has some devices and not others can be
compared with it call by call. [Picture records](#picture-records) add what the
video hardware computes, which no call shows. It needs a `-DREFCORE_HOOKS=ON`
build.

```
refcore run --rom ROM --state S --frames 60 --stream s.bin [--stream-from N] [--stream-start start.mln]
            [--no-picture-records]
refcore join --rom ROM --state START --stream s.bin --device timers|dma|sound
refcore quirks --rom ROM --dir quirks
refcore cases --rom ROM --dir cases
refcore pictures --rom ROM --dir pictures
scripts/streamdiff.py [--tag DEVICE]... s.bin [other.bin|other.txt]
scripts/quirks.py [--cases quirks] [s.bin...]
scripts/stream.py --bin build/refcore --rom ROM --work DIR STATE... boot
```

`START` is the state the stream starts from: `S`, or with `--stream-from` the
file `--stream-start` writes. `join` and `streamdiff.py` name the first record
that differs. `stream.py` runs all of the above and is the test.

## Format

Little-endian. A header, then records of 40 bytes.

| bytes | header |
|---|---|
| 8 | `RCSTRM01` |
| 4 | record size, 40 |
| 4 | length of the names that follow |
| 8 | number of the first frame |
| length | the kind names on one line, the device names on the next, in number order |

| bytes | record |
|---|---|
| 1 | kind |
| 1 | device that made the call |
| 1 | device that received it |
| 1 | depth: calls open around this one |
| 1 | `CurCPU`: 0 in the ARM9 half of a slice, 1 in the ARM7 half and the scheduler pass |
| 3 | zero |
| 8 | ARM9 timestamp when the call was made, in ARM9 clocks |
| 8 | ARM7 timestamp |
| 4 × 4 | arguments `a` `b` `c` `d` |

A record is written when the call is made. The records that follow with a
greater depth happened inside it. Where an argument is the call's result, it is
the value on return.

The text form, printed by `streamdiff.py` with one stream and read by it as the
second file, is one record per line: `kind from to depth cpu ts9 ts7 a b c d`,
the arguments in hexadecimal.

## Devices

`CPU` `Sched` `IRQ` `Timer` `DMA` `IPC` `Cart` `GX` `SPU` `SPI` `RTC` `Wifi`
`LCD` `GPU2D` `VRAM` `Math` `Keys` `MemCtl` `GBA` `RAM` `Host` `Other`
`Geometry` `Raster` `Views` `Sprites` `Lines2D` `Output`

`Sched` is the main loop, the event list and the CPU stop bits. `Host` is the
caller of `RunFrame` and the receiver of sound samples. Bus addresses map to
devices by GBATEK's IO map (`AddressTag` in `src/stream.cpp`). The `to` of a `Read` or
`Write` comes from the address aligned to the access, as the registers see it. `a` is the
address as given, which a DMA channel may leave unaligned.

The video hardware has one name for each part that can be joined on its own:

| name | part | registers it owns |
|---|---|---|
| `LCD` | line timing and display capture | `DISPSTAT`, `VCOUNT`, `0x04000064-0x0400006B`; takes the `LCDPower` call |
| `GPU2D` | the 2D engines' registers and counters | `0x04000000-0x04000003`, `0x04000008-0x0400005F`, `0x04001000-0x0400106B` |
| `GX` | the command FIFO | ARM9 `0x04000400-0x04000603`, which ends in `GXSTAT` |
| `Geometry` | the geometry engine | ARM9 `0x04000604-0x040006A3` |
| `Raster` | the 3D rasteriser | `DISP3DCNT`, ARM9 `0x04000320-0x040003FF` |
| `Views` | the linear copies of VRAM that renderers read | |
| `Sprites` | the sprite lines | |
| `Lines2D` | the background and composed lines | |
| `Output` | the screens | `MASTER_BRIGHT` (`0x0400006C`, `0x0400106C`) |

## Kinds

| kind | arguments |
|---|---|
| `Frame` | end of a frame: `a` frame number, `c d` system time |
| `Turn`, `TurnEnd` | `a` 0 CPU executes, 1 DMA turn, 2 3D stall turn; `b` halt state, IRQ line << 8; `c d` the CPU's target (`Turn` only) |
| `Read`, `Write` | `a` address, `b` width in bits, `c` bus (0 ARM9, 1 ARM7), `d` value |
| `Pass` | scheduler pass: `a` the event mask it walks, `b` 1 in sleep mode, `c d` system time |
| `Fire` | `a` event, `b` function, `c` parameter |
| `Schedule` | `a` event, function << 8, periodic << 16, dropped << 17, target moved earlier << 18; `b` parameter; `c` delay; `d` low word of the event time |
| `Cancel` | `a` event, `b` 1 if it was scheduled |
| `SetIRQ`, `ClearIRQ` | `a` CPU, `b` interrupt number |
| `IRQLine` | the line into a CPU changed: `a` CPU, `b` level |
| `Stop`, `Resume` | `a` CPU, `b` stop bits |
| `Halt` | `a` CPU, `b` state asked for, `c` state before, `d` 1 if ignored |
| `GXStall`, `GXUnstall`, `Sleep` | |
| `DMACheck`, `DMAStopMode`, `DMAInMode` | `a` CPU, `b` start mode, `d` result of `DMAInMode` |
| `DMAStart` | `a` channel (CPU << 2 \| number), `b` source, `c` destination, `d` control |
| `DMARun` | `a` channel, `b` running, `c` units left, `d` units of this start |
| `DMAStall` | `a` channel, `b` 1 if it is executing and stalls |
| `Timers` | catch-up: `a` CPU, `b` mask of checked timers, `c` cycles |
| `TimerOverflow` | `a` timer 0 to 7, `b` cycles since it overflowed |
| `GXRun` | 3D catch-up: `a b` the engine's timestamp before |
| `GXCycles` | `d` cycles a stalled ARM9 may advance |
| `GXCheckIRQ`, `GXCheckDMA`, `GXVBlank` | |
| `GXEnable` | `a` geometry, `b` rendering |
| `GXXPos` | `a` value, `b` mask |
| `StartFrame`, `BlankFrame`, `Restart3D` | |
| `LCDPower`, `SPUPower`, `WifiPower` | `a` the power register value |
| `CartDMA` | `a` CPU |
| `CartSelect` | `a` CPU that owns the slot |
| `Sample` | one mixed sample: `a` left, `b` right |
| `MapWRAM` | `a` WRAMCNT |
| `Keys` | `a` key mask |
| `Touch` | `a` x, `b` y, `c` 1 if touched |
| `Capture` | eight bytes of a line that display capture writes: `a` offset in VRAM, counted from the start of bank A, `b` 512-byte block it marks as written, `c d` the bytes |

## Picture records

Polygons, sprites, lines and the picture make no call. The picture records hold
them, so that a wrong one shows at its first record. A recording holds them
unless it is made with `--no-picture-records`; without them it is the same
stream less those records (`stream.py` checks it).

| kind | made | arguments |
|---|---|---|
| `Pictures` | before the first frame | says that the picture records follow |
| `GXCommand` | each entry the geometry engine takes from the command FIFO | `a` command, `b` parameter, `c` the bits of `GXSTAT` the engine sets (1 and 15, the matrix stack levels in 8 to 13), `d` cycles it adds |
| `GXFinishWork` | the engine runs out its pipelines | `a` cycles given, `d` 1 if it is still busy |
| `SubmitPolygon` | each polygon written to polygon RAM | `a` index in polygon RAM, `b` vertices, `d` hash of the polygon |
| `RenderList` | VBlank, with the geometry engine on | `a` polygons in the list rendering holds, `d` hash of its polygon RAM indices, 16 bits each; `b` opaque polygons and `c` vertices submitted since the last swap |
| `VRAMFlat` | each refresh of a view | `a` view, `d` 1 if it changed |
| `RenderFrame` | line 215 | `a` textures changed, `b` texture palettes changed, `c` `FrameIdentical` |
| `ScanlineFinalPass` | each 3D line finished | `a` line, `d` hash of its 256 colours |
| `DrawSprites` | each sprite line, per engine | `a` engine, `b` line, `c` hash of `OBJLine` (1024 bytes), `d` hash of `OBJWindow` (256 bytes) |
| `DrawScanline` | each composed line, per engine | `a` engine, `b` line, `d` hash of the 256 colours before the output stage |
| `OutputLine` | HBlank of the scheduler's lines 0 to 191, drawn or not | `a` line, `b` `VCount`, `c d` hash of that row of the top and bottom screens in the back buffer |
| `FinishFrame` | end of a frame | `a` the front buffer |

The views are 0 `ABG`, 1 `AOBJ`, 2 `BBG`, 3 `BOBJ`, 4 `ABGExtPal`,
5 `AOBJExtPal`, 6 `BBGExtPal`, 7 `BOBJExtPal`, 8 `Texture`, 9 `TexPal`.

### Hashes

A hash is the low 32 bits of XXH64 with seed 0 (Blood `std.hash.xxh64`) over the
values named, little-endian.

A polygon is hashed as words of 32 bits: `NumVertices`, `Attr`, `TexParam`,
`TexPalette`, `Degenerate`, `FacingView`, `Translucent`, `IsShadowMask`,
`IsShadow`, `WBuffer`, `Type`, `VTop`, `VBottom`, `YTop`, `YBottom`, `XTop`,
`XBottom`, `SortKey`, then for each of its vertices `FinalZ`, `FinalW`,
`Position[4]`, `Color[3]`, `TexCoords` (s in the low half), `Clipped`,
`FinalPosition[2]`, `FinalColor[3]`.

| left out | why |
|---|---|
| `HiresPosition` | not written for a vertex with W = 0, and only the OpenGL renderer reads it |
| `FinalZ`, `FinalW` and `Vertices` from `NumVertices` on | left from an earlier polygon |
| the `Vertices` pointers | the vertices are hashed in their place |
| the 3D picture's border columns, second layer, depth, attribute and stencil buffers | `ScanlineFinalPass` hashes the colours the 2D engine reads; a difference in the others shows when it reaches one |

### Reading them

A core passes over a picture record when the part that makes it is not in the
core. The `to` names the part. `GXCommand` and `GXFinishWork` are also made when
the command FIFO is in the core, which needs a command's cycles. `VRAMFlat` is
also made when the renderer that reads the view is in the core, and for a 2D
engine's view (0 to 7) when the 2D engines' registers are. Every other record
must match.

A core states for each frame whether it draws it, before it runs the frame.
`core/nds` takes `Host.draw` when the frame starts, or at the wake-up when a load
brought a frame that sleep mode had cut, and draws nothing without a picture
block. In a frame that is drawn, every record of a part in the core must match,
so a line that is not drawn fails at the next record. In a frame that is not
drawn, `ScanlineFinalPass`, `DrawSprites`, `DrawScanline` and `OutputLine` are
passed over. The reader never takes a missing call to mean that a frame is not
drawn.

A core takes from the record the hashes of an `OutputLine` row that a frame that
was not drawn left in the framebuffer.

`DrawSprites` of an engine that is off and `OutputLine` of a line that is not drawn hash what
the buffers still hold from before.

A core with a part's code can read a stream without picture records: the part's
own records have nothing to match and are dropped. The joins of `refcore join`
pass over picture records.

## What is and is not in it

- A CPU's own accesses to main RAM, work RAM and BIOS are not calls between
  devices and are not recorded. Every other bus access is, including those DMA
  and sound make to RAM.
- Recording changes no hash of a run (`stream.py` checks it).
- `--stream` cannot be combined with `--threaded-3d`.
- `--stream-from` needs `--no-picture-records`. The screens, the sprite lines, the front
  buffer's number and the views' dirty bits are in no savestate, so a core that starts from
  one in mid-run cannot match their records.
- Of what the host does to the console, only keys, touch and the frame end are
  recorded. The microphone is not, and the DSi is not covered.

## Joins

`join` makes the recorded calls into one device and requires every call into
it and by it, with arguments and timestamps, to match. Scheduler and interrupt
calls run; other devices are answered from the stream; RAM, interrupt registers
and timers that the device does not own are filled with junk first.

A device needs more than the calls into it. The join supplies these from the
stream, and so must a core that joins the device:

| device | input |
|---|---|
| all three | both CPU timestamps and `CurCPU` |
| DMA | the targets of both CPUs (`Turn`) |
| DMA | events others schedule during a run, which can end it early |
| DMA | bus timings, set by EXMEMCNT, WIFIWAITCNT, POWCNT2 and WRAMCNT writes |
| timers | the timer timestamps, which sleep mode sets without running the timers (`Pass` with `b` 1) |
| sound | the host's output depth: give `join` the recording's `--audio-bits` |

The host also chooses the sound unit's interpolation and bias, for which
`refcore` has no option. Ordinary play may never schedule an event inside a DMA
run or enter sleep mode, so the `cut-dma` and `sleep` cases cover those two.

A join tests only what its stream makes the device do. A game that uses nothing
but immediate ARM9 DMA says nothing about the other start modes or the ARM7's
channels. The `cases` streams cover those.

## DMA and timer cases

`cases` drives the DMA channels and the timers with register writes on a freshly
booted console (the writes are in `src/cases.cpp`, and in each case's stream).
Join a `dma-` case to `dma` and a `timer-` case to `timers`. The CPUs do not
run. LCD, card, geometry and scheduler events do, and raise the start signals.

| case | what it makes the reference do |
|---|---|
| `dma-grid` | six units of both widths and every address step, between every pair of memory regions, on both CPUs |
| `dma-bursts` | 250 units to and from main RAM and each other region, under four GBA slot and Wi-Fi timings |
| `dma-crossing` | an address that runs into or out of main RAM during a transfer |
| `dma-cut` | turns too short for the transfer, and a turn that ends at its target to the cycle with a second channel waiting |
| `dma-count-zero`, `dma-count-mask` | a count of 0, and count bits above a channel's width |
| `dma-registers` | CNT, SAD, DAD and fill register accesses of 16 and 32 bits, and a channel that starts another |
| `dma-running-writes` | CNT, SAD and DAD written while a channel runs |
| `dma-vblank`, `dma-hblank`, `dma-display-start`, `dma-display-fifo` | the video start modes, with repeat and reload |
| `dma-never-start` | the two start modes the reference does not implement |
| `dma-card` | card starts on both CPUs, also with data already waiting |
| `dma-gxfifo` | batches around 112 words, a full command FIFO, two channels on it |
| `dma-gxfifo-reenable` | a channel disabled and enabled between two batches keeps its count; one enabled as immediate within a batch ends it without a FIFO check |
| `timer-prescalers` | every prescaler on every timer, changed while running |
| `timer-cascade` | count-up chains, also broken, stopped, and next to the other CPU's |
| `timer-reloads` | reload, stop and start while running, many overflows in one catch-up |

gcov of the reference under `cases` shows every line of `DMA.cpp` run but
`DoSavestate` and the end of a batch on the ARM7, which has no start mode that
runs in batches, and every line of the timer functions in `NDS.cpp`. The cases
leave the DSi's NDMA out.

## Picture cases

`pictures` drives the video hardware through paths a recorded game may leave
out (the writes are in `src/pictures.cpp`, and in each case's stream).

| case | what it makes the reference do |
|---|---|
| `shadows` | shadow masks and shadow polygons with and without antialiasing; a frame whose first shadow polygon comes before any mask, after a frame that ends on one; mask lines that do not clear the stencil |
| `vcount` | `VCOUNT` written in mid-frame, forwards and backwards, out of the visible lines and back, past line 215, past the frame's end |
| `power` | each 2D engine, the rasteriser, the geometry engine and the LCD powered off and on in mid-frame and over a frame start; forced blank |
| `screen-swap` | the screens swapped in mid-frame |
| `obj-ext-pal` | object extended palettes from bank F, bank G and both; F rewritten while unmapped |
| `stale-view` | a texture change whose dirty bits a background view takes, so that the 3D picture stays stale; the same change without the background is seen |
| `repeated-3d` | a 3D picture whose input repeats, then changes in clear colour, fog, texture, palette and polygons |
| `capture` | display capture of every size, mode and source into three banks at every offset; VRAM display and the display FIFO as source B; banks that are not LCDC; engine A's display modes |

## Scheduler quirks

`quirks` forces each one with register writes on a freshly booted console (the
writes are in `src/quirks.cpp`, and in each case's stream). `quirks.py` counts
them, in the cases and in any other stream.

| case | behaviour of the reference |
|---|---|
| `cancelled-fires` | a pass walks a copy of the event mask: an event cancelled by an earlier one still fires if due |
| `due-not-fired` | an event scheduled in a pass does not fire in it, even if due |
| `dropped-schedule` | `ScheduleEvent` on a scheduled event does nothing |
| `cpu-time-now` | a one-shot event is timed from the current CPU's timestamp, not the pass's time |
| `halt-ignored` | `Halt(2)` does nothing when the CPU is halted |
| `late-timer` | timers count only when the loop or a register access runs them |
| `late-3d` | the geometry engine works only when run |
| `fifo-stall` | a DMA into a full command FIFO stops and goes on when the engine has drained it |
| `cut-dma` | an event scheduled during a DMA run pulls in the end of its turn |
| `sleep` | sleep mode moves the timers along without running them |
