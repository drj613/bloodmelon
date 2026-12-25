# core

The emulator core, in Blood. `nds/` is the console. `geometry/`, `render2d/` and `render3d/`
are parts of the video hardware. `bloodmelon/` is a program that runs a savestate and reports
what it is asked about, and `observe/` is the library behind it. `capture/` is the [file format
for recorded runs](capture/README.md), with its writer, reader and queries.

## bloodmelon

One request in, one JSON answer out: load a savestate, run frames, report values, pointer
chains, lists, breakpoint hits and writes. There is no server and no session.

```sh
cd core/bloodmelon
blood build --release --lto thin -o bloodmelon .
```

```sh
bloodmelon run '{"state":"state.mln","rom":"game.nds","bios":"bios",
    "frames":30,"trace":{"first":"[0x02000000]+4@u32"},
    "breaks":[{"name":"irq","pc":"0xFFFF0018","capture":{"back":"lr"}}],"keep":"a.json"}'
bloodmelon query '{"run":"a.json","fields":["first"],"changes":true}'
```

`bloodmelon help` lists every operation, field and expression, with an example of each.

A request is checked whole before anything runs. A failure is
`{"ok":false,"error":{"code","message","next"}}` with exit status 1. A run that fails after its
savestate has loaded also answers with what it observed until then. Every answer carries hashes
of the program, the BIOS, the ROM, the save and the savestate, and its frame numbers.

Observing changes nothing: a read takes no bus clocks and makes no address-cache entry, a
hardware register is never read, and breaks and watches leave every clock as it was. Hits and
writes past `max_hits` are counted. A run keeps at most 64 MiB of results and stops with
`"stopped":"memory"` when it reaches that; `from` goes on from there.

Known limits:

- A game that uses display capture needs `--stream`, a recording by tools/refcore of the same
  savestate, for the captured pixels. The request's inputs must be the recording's, and a poke
  that changes what the program does parts from it. Without one, the run ends with an error
  at the first captured line.
- While a CPU has a break, its loop looks up every instruction. On one game scene a frame
  takes 3% more host instructions with a break on the ARM9 and 0.2% more with one on the
  ARM7, and each hit about 700 to 900 more.
- A CPU has at most 128 break addresses.
- A watch's address is worked out once, when the state loads.
- A watch on video memory is by address: a write through another mapping of the same bank
  is not seen. A write a recording makes for a missing device, such as display capture, is
  not seen either.
- A watch lists a write before the bus takes it, so it also lists one that the hardware drops,
  such as an ARM9 byte store to video memory.

## nds

Both CPUs of the DS, their memories (main RAM, shared and ARM7 WRAM, ITCM, DTCM, BIOS), the
video memory (VRAM banks A to I with `VRAMCNT`, the palettes and OAM), CP15 with the
protection unit, the access timing tables, the main loop with its event list, interrupts,
halt and sleep, the timers, the DMA channels, IPC, the divider and square root, the keys and
the pen, the system control registers, the timing of the LCD, the registers and counters of
the 2D engines and the display FIFO, the 3D engine's command FIFOs, geometry engine and
registers, the sound unit with its mixer, the cartridge slot with a retail cartridge and its
save memory or with a homebrew cartridge, slot 2 with nothing in it, the SPI bus with power
management, the firmware flash, the touch screen controller and the microphone, the real-time
clock, and the Wi-Fi unit with its built-in access point. The behaviour is that of melonDS
94f9bf5, its bugs included.

Nothing is drawn yet. A run can read the
[boundary stream](../tools/refcore/STREAM.md) of the reference, made by
[tools/refcore](../tools/refcore/README.md): every call between the CPUs, the loop and the
devices. The core runs its own loop, and each call it makes must be the next record of the
stream. Without a stream a run stops at the first line that display capture would write to
VRAM, with an error that names the 2D engines: the captured pixels come from the stream.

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
`./unchecked.sh OUT` builds it that way from a copy of `core/`. That build stops at the
first captured line.

```sh
./gen.py path/to/melonDS/src/ARM_InstrTable.h           # write them
./gen.py path/to/melonDS/src/ARM_InstrTable.h --check   # fail if they differ
```

### State

| Where | What |
|---|---|
| `Sys.guest` | Console state outside the CPUs and the arena: protection runs, the loop, the event list, and the registers and buffers of every device |
| `Sys.derived` | Translation cache, TCM placement, ARM7 code times |
| `Sys.host` | Hooks, write watches, trace switch and hashes, instruction counts, the stream, the audio output, the Wi-Fi frame queues, the ROM, the save and firmware ranges to write and, in a console that draws, the picture block |
| `Cpu` (one per CPU) | Registers, banks, pipeline, fetch state and working copies of its lines |
| `Arena` | One array `b` with every RAM and per-page table, and beside it the flat views of VRAM that the renderers read. Mapped by the host |

A snapshot is `Sys.guest`, both `Cpu`s, the regions of `b` the guest writes, the views and,
in a console that draws, the picture block unless it is stale. `rederive` rebuilds the
derived state. It cannot rebuild a view: what one holds depends on when it was last looked at.
`take_snapshot` and `restore_snapshot` copy a snapshot. `save_state` and `load_state` write
and read melonDS savestates. A savestate leaves out part of `Sys.guest`, such as the
divider's operands and the audio resampler, and also the views and the picture, which a
load zeroes.

A `Sys` is 1.5 MiB. A dev build builds one through temporaries that pass the default 8 MiB
stack, so a program that builds one raises its stack limit first.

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
```

`STATE` is a melonDS savestate (version 14, gzipped or not) or the word `boot`, which starts
the program of the ROM given with `--rom`. `STREAM` is the reference's stream from that start,
and `BIOSDIR` holds the `bios9.bin` and `bios7.bin` the reference used. Make the stream and the
expected hashes with a hooks build of refcore:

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

`follow` takes `--rom` and `--save`, `bench` also `--hooks` and `--rederive`, and `replay` all
options.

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

### The loop

`run` returns at each frame end and at the stops of `Stopped`: a hook, a system time
(`host.until`), a pause (`host.pause`, or `host.pause_in` counting down instructions and turn
ends), or an error. It keeps its place in `Guest.conductor`, so a stop may come anywhere,
inside a CPU's turn included, and the next call goes on as if there had been none.

`touch_screen` and `release_screen` move the pen. A state load lifts it and puts it at (0, 0).
melonDS keeps the position over a load, and has an uninitialized one in a new process.

A guest that turns the power off stops the console: the sound output is cleared, the
microphone closes, the slice finishes and the frame ends. `powered_off` is true from then on,
and every `run` returns a frame of 263 lines at once, with no time passed, as `RunFrame` does.
A host that runs to `host.until` checks `powered_off`, since that time never comes. A state load
or an earlier snapshot turns the console on.

A device is added by naming its tag in `WRITTEN` (`stream.blood`) and taking over its stubs
there: its calls then run instead of being answered.

### Audio

The mixer's output goes into `sys.host.audio` as 48000 Hz stereo. `sound_read_output` takes
it from there. The buffer holds 2047 frames, and a full one drops its oldest. With
`sys.host.audio.on = false` there is no resampling and no output; registers, memory accesses,
event times, mixed samples and savestate fields are the same.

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
| [tools/spu-vectors](../tools/spu-vectors/README.md) | The sound unit matches the reference's, call for call and sample for sample |
| [tools/spi-rtc-vectors](../tools/spi-rtc-vectors/README.md) | The SPI bus, its chips, the microphone and the clock match the reference's |
| [tools/wifi-vectors](../tools/wifi-vectors/README.md) | The Wi-Fi unit matches the reference's, call for call, with the frames it sends and its state |
| `../../tools/io-vectors/gate.sh WORK REF` | [IPC, the divider and root, the keys and the I/O registers](../tools/io-vectors/README.md) match on constructed accesses |
| `nds vectors FILE` | Single instructions match, on the vectors of [tools/cpufuzz](../tools/cpufuzz/README.md) |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --all` | [Programs that change the memory map while they run](../tools/testroms/remap/README.md) match |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --suite ../../tools/testroms/mainloop` | [Programs for the main loop](../tools/testroms/mainloop/README.md) match |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --suite ../../tools/testroms/vram` | [Programs for video memory](../tools/testroms/vram/README.md) match |
| `../../tools/testroms/gpu2d/check.py --ref REFCORE --core ./nds` | [Programs for the 2D engines' state](../tools/testroms/gpu2d/README.md) match, call for call and section for section |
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
- Nothing is drawn. The 2D engines keep their registers, counters, window states and views of
  VRAM, but compose no line, draw no sprite and output no screen. The 3D engine builds the
  list of polygons for each frame, and the rasteriser never reads it.
- No host here links two consoles over Wi-Fi or carries the network behind the access point.
- Display capture writes VRAM from inside the 2D engine. With a stream the captured lines
  come from its `Capture` records; without one the first captured line stops the run.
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
