# core

The emulator core, in Blood. `nds/` is the console. `geometry/`, `render2d/` and `render3d/`
are parts of the video hardware. `capture/` is the [file format for recorded
runs](capture/README.md), with its writer, reader and queries.

## nds

Both CPUs of the DS, their memories (main RAM, shared and ARM7 WRAM, ITCM, DTCM, BIOS), the
video memory (VRAM banks A to I with `VRAMCNT`, the palettes and OAM), CP15 with the
protection unit, the access timing tables, the main loop with its event list, interrupts,
halt and sleep, the timers, the DMA channels, IPC, the divider and square root, the keys and
the pen, the system control registers, the timing of the LCD, the sound unit with its mixer,
the cartridge slot with a retail cartridge and its save memory or with a homebrew cartridge,
slot 2 with nothing in it, the SPI bus with power management, the firmware flash, the touch
screen controller and the microphone, and the real-time clock. The behaviour is that of melonDS
94f9bf5, its bugs included.

The other devices are not in the loop yet. A run reads the
[boundary stream](../tools/refcore/STREAM.md) of the reference, made by
[tools/refcore](../tools/refcore/README.md): every call between the CPUs, the loop and the
devices. The core runs its own loop. Each call it makes must be the next record of the
stream, and a call into a missing device is answered with what the reference did during it.
Without a stream such a call stops the run with an error that names the device.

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
first call into a missing device, so it is for reading the generated code, not for games.

```sh
./gen.py path/to/melonDS/src/ARM_InstrTable.h           # write them
./gen.py path/to/melonDS/src/ARM_InstrTable.h --check   # fail if they differ
```

### State

| Where | What |
|---|---|
| `Sys.guest` | Console state outside the CPUs and the arena: protection runs, the loop, the event list, and the registers and buffers of every device |
| `Sys.derived` | Translation cache, TCM placement, ARM7 code times |
| `Sys.host` | Hooks, trace switch and hashes, instruction counts, the stream, the audio output, the ROM, the save and firmware ranges to write and, in a console that draws, the picture block |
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

### Execute hooks

`run_cpu` returns true before the instruction at a hooked address runs, with the address in
`hooks[num].stop_pc`, and the next call resumes it. It stops the same way, with `pause_hit`
set, when `pause_in` runs out inside a turn. `set_pc` and `load_state` forget the stop,
so a hook on the new instruction stops again. A CPU with no hooks, no trace and no pending pause
runs a loop that looks none of them up.

### Checks

| Command | What it shows |
|---|---|
| `nds replay` against `refcore run --hash` | Frames of a real program match the reference, call for call, from a savestate or from the ROM |
| `nds follow` on the streams of `refcore quirks` | Nine of the ten rare scheduler cases. It cannot make the sleeping pass of `sleep` |
| `nds follow` on the streams of `refcore cases` | DMA and timer cases match, call for call |
| [tools/cart-vectors](../tools/cart-vectors/README.md) | The cartridge slot matches the reference's, call for call, with the save memory and the state |
| `nds replay --pause SEED` | Stopping and resuming changes nothing |
| `blood test` | Direct boot of two ROMs, stops, savestates, snapshots, the loop's scheduling rules, and the places of the sound unit, the cartridge slots and the chips on the serial ports in the console |
| [tools/spu-vectors](../tools/spu-vectors/README.md) | The sound unit matches the reference's, call for call and sample for sample |
| [tools/spi-rtc-vectors](../tools/spi-rtc-vectors/README.md) | The SPI bus, its chips, the microphone and the clock match the reference's |
| `../../tools/io-vectors/gate.sh WORK REF` | [IPC, the divider and root, the keys and the I/O registers](../tools/io-vectors/README.md) match on constructed accesses |
| `nds vectors FILE` | Single instructions match, on the vectors of [tools/cpufuzz](../tools/cpufuzz/README.md) |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --all` | [Programs that change the memory map while they run](../tools/testroms/remap/README.md) match |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --suite ../../tools/testroms/mainloop` | [Programs for the main loop](../tools/testroms/mainloop/README.md) match |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --suite ../../tools/testroms/vram` | [Programs for video memory](../tools/testroms/vram/README.md) match |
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
- 3D, Wi-Fi and the 2D engines are not in the loop: a run stops at its first call into one
  without a stream. The LCD keeps time but draws nothing, and the display FIFO's pixels are not
  kept. Their state loads and saves.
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
