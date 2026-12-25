# core

The emulator core, in Blood. `nds/` is the console. `geometry/`, `render2d/` and `render3d/`
are parts of the video hardware.

## nds

Both CPUs of the DS, their memories (main RAM, shared and ARM7 WRAM, ITCM, DTCM, BIOS), CP15
with the protection unit, and the access timing tables. The behaviour is that of melonDS
94f9bf5, its bugs included.

There are no devices and no scheduler yet. A run takes its turns from a log of the reference,
made by [tools/refcore](../tools/refcore/README.md), and that log also answers every access
outside RAM.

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

```sh
./gen.py path/to/melonDS/src/ARM_InstrTable.h           # write them
./gen.py path/to/melonDS/src/ARM_InstrTable.h --check   # fail if they differ
```

### State

| Where | What |
|---|---|
| `Sys.guest` | Console state outside the CPUs and the arena, with the protection runs |
| `Sys.derived` | Translation cache, TCM placement, ARM7 code times |
| `Sys.host` | Hooks, trace switch and hashes, instruction counts, the log |
| `Cpu` (one per CPU) | Registers, banks, pipeline, fetch state and working copies of its lines |
| `Arena` | One array with every RAM and per-page table, mapped by the host |

A snapshot is `Sys.guest`, both `Cpu`s and the arena. `rederive` rebuilds everything else.

### Use

```
nds replay STATE LOG FRAMES BIOSDIR [OPTION...]
nds bench  STATE LOG FRAMES BIOSDIR [OPTION...]
```

`STATE` is a melonDS savestate (version 14, gzipped or not), `LOG` the reference's log from
that state, and `BIOSDIR` holds the `bios9.bin` and `bios7.bin` the reference used. Make the
log and its expected output with a hooks build of refcore:

```sh
refcore run    --rom ROM --state S --frames 60 --oracle LOG
refcore replay --rom ROM --state S --frames 60 --oracle LOG --out REF.tsv
nds replay S LOG 60 BIOSDIR | cmp - REF.tsv
```

`replay` prints one line a frame: registers, hashes of the RAMs and a hash of every
instruction run. It exits with a message at the first access, time or instruction count that
differs from the log. `bench` runs without the trace and prints totals from the hardware
counters.

| Option | Meaning |
|---|---|
| `--no-check` | Do not compare accesses with the log |
| `--no-trace` | Run the loop without the instruction trace; its columns then count nothing |
| `--hooks FILE` | Hook the addresses in `FILE`, lines of `x CPU HEXADDR` (CPU 9 or 7) |
| `--print-hits` | Print the registers at every stop on stderr |
| `--churn SEED` | Add and remove hooks at every stop |
| `--rederive N` | Rebuild all derived state after about one turn in `N` |

### Execute hooks

`run_cpu` returns `Stop.Hook` before the instruction at a hooked address runs, and the next call
resumes it. `set_pc` and `load_state` forget the stop, so a hook on the new instruction stops
again. A CPU with no hooks and no trace runs a loop that looks neither up.

### Checks

| Command | What it shows |
|---|---|
| `nds replay` against `refcore replay` | Frames of a real program match the reference |
| `nds vectors FILE` | Single instructions match, on the vectors of [tools/cpufuzz](../tools/cpufuzz/README.md) |
| `../../tools/testroms/remap/remap.py --ref REFCORE --core ./nds --all` | [Programs that change the memory map while they run](../tools/testroms/remap/README.md) match |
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
- No devices, scheduler or video: nothing runs without a log.
- Savestates load but are not written. The loader reads the sections the CPUs and their
  memories use: `NDSG`, `ARM9`, `CP15` and `ARM7`.
- When the ARM9 takes an exception whose vector it may not execute, melonDS stops the
  emulator. Here `Sys.guest.bad_vector` is set and the replay fails.
