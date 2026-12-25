# core

The emulator core, in Blood. `nds/` is the console. `geometry/`, `render2d/` and `render3d/`
are parts of the video hardware.

## nds

Both CPUs of the DS, their memories (main RAM, shared and ARM7 WRAM, ITCM, DTCM, BIOS), CP15
with the protection unit, the access timing tables, the main loop with its event list,
interrupts, halt and sleep, the timers, the system control registers and the timing of the
LCD. The behaviour is that of melonDS 94f9bf5, its bugs included.

The other devices are not in the loop yet. A run reads the
[boundary stream](../tools/refcore/STREAM.md) of the reference, made by
[tools/refcore](../tools/refcore/README.md): every call between the CPUs, the loop and the
devices. The core runs its own loop. Each call it makes must be the next record of the
stream, and a call into a missing device is answered with what the reference did during it.
Without a stream such a call stops the run with an error that names the device.

### Build

Needs Blood 0.0.22 on Linux x86-64.

```sh
cd core/nds
BLOOD_QUERY_V2_COLD=1 blood build --release --lto thin -o nds .
BLOOD_QUERY_V2_COLD=1 blood test
```

Two files are written by `gen.py` from the instruction table of melonDS and are never edited:
`gen_dispatch.blood` (which function runs each opcode) and `gen_forms.blood` (one function for
each handler and CPU). Everything else is written by hand.

`checked.blood` holds `CHECKED`. With `false` the core records no calls and reads no stream.
`./unchecked.sh OUT` builds it that way from a copy of the directory. That build stops at the
first call into a missing device, so it is for reading the generated code, not for games.

```sh
./gen.py path/to/melonDS/src/ARM_InstrTable.h           # write them
./gen.py path/to/melonDS/src/ARM_InstrTable.h --check   # fail if they differ
```

### State

| Where | What |
|---|---|
| `Sys.guest` | Console state outside the CPUs and the arena: protection runs, the loop, the event list, interrupts, timers, system control and LCD registers |
| `Sys.derived` | Translation cache, TCM placement, ARM7 code times |
| `Sys.host` | Hooks, trace switch and hashes, instruction counts, the stream |
| `Cpu` (one per CPU) | Registers, banks, pipeline, fetch state and working copies of its lines |
| `Arena` | One array with every RAM and per-page table, mapped by the host |

A snapshot is `Sys.guest`, both `Cpu`s and the arena. `rederive` rebuilds everything else.

### Use

```
nds replay STATE STREAM FRAMES BIOSDIR [OPTION...]
nds bench  STATE STREAM FRAMES BIOSDIR
nds follow STATE STREAM BIOSDIR
```

`STATE` is a melonDS savestate (version 14, gzipped or not), `STREAM` the reference's stream
from that state, and `BIOSDIR` holds the `bios9.bin` and `bios7.bin` the reference used. Make
the stream and the expected hashes with a hooks build of refcore:

```sh
refcore run --rom ROM --state S --frames 60 --stream STREAM --hash all,insns --out REF.tsv
nds replay S STREAM 60 BIOSDIR > OURS.tsv
```

`replay` prints one line a frame under the column names of `refcore run --hash`: registers,
timestamps, hashes of the RAMs and a hash of every instruction run. It exits with a message
at the first record the core does not make as the stream has it. A `STREAM` of `-` is read
from standard input, so a long run needs no file:

```sh
refcore run --rom ROM --state S --frames 600 --stream /dev/fd/3 3>&1 >/dev/null |
    nds replay S - 600 BIOSDIR > OURS.tsv
```

`bench` runs without the trace and prints totals from the hardware counters; they include
the reading of the stream. `follow` makes the calls of a stream that no main loop produced,
as `refcore quirks` writes them.

| Option of `replay` | Meaning |
|---|---|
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

A device is added by naming its tag in `WRITTEN` (`stream.blood`) and taking over its stubs
there: its calls then run instead of being answered.

### Execute hooks

`run_cpu` returns `Stop.Hook` before the instruction at a hooked address runs, and the next call
resumes it. `set_pc` and `load_state` forget the stop, so a hook on the new instruction stops
again. A CPU with no hooks, no trace and no pending pause runs a loop that looks none of them up.

### Checks

| Command | What it shows |
|---|---|
| `nds replay` against `refcore run --hash` | Frames of a real program match the reference, call for call |
| `nds follow` on the streams of `refcore quirks` | Ten rare scheduler cases |
| `nds replay --pause SEED` | Stopping and resuming changes nothing |
| `blood test` | The arena's size, stops and state loading, and the loop's scheduling rules |
| `nds vectors FILE` | Single instructions match, on the vectors of [tools/cpufuzz](../tools/cpufuzz/README.md) |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --all` | [Programs that change the memory map while they run](../tools/testroms/remap/README.md) match |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --suite ../../tools/testroms/mainloop` | [Programs for the main loop](../tools/testroms/mainloop/README.md) match |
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
- DMA, IPC, the cartridge, 3D, sound, SPI, the clock chip, Wi-Fi, 2D, VRAM, the math
  registers and the keys are not in the loop: nothing runs without a stream. The LCD keeps time
  but draws nothing, and the display FIFO's pixels are not kept.
- Savestates load but are not written. The loader reads the sections of the written parts:
  `NDSG`, `ARM9`, `CP15`, `ARM7`, and of `GPUG` and `GP2A` the LCD's registers.
- A request for GBA mode ends the run with an error.
- When the ARM9 takes an exception whose vector it may not execute, melonDS stops the
  emulator. Here `Sys.guest.bad_vector` is set and the replay fails.
