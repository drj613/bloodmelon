# refcore

The melonDS core as a headless, deterministic program: no Qt, no Lua, software renderer only. It
is the reference side of the [judge](../judge/README.md) and the C++ baseline for benchmarks.
Test tooling, not part of the new core.

You supply the melonDS source tree, the ROM, the save and the savestates. None of them are in
this repository.

## Build

The target is upstream melonDS commit `94f9bf534cdd1e8f89232607241aef6ca9f23882` (savestate
version 14.0).

```sh
git clone https://github.com/melonDS-emu/melonDS && git -C melonDS checkout 94f9bf5
cmake -S tools/refcore -B .work/refcore-build -DMELONDS_SRC=$PWD/melonDS
cmake --build .work/refcore-build -j4
```

Needs Linux, GCC, CMake, make and zlib. `profile` also needs `nm`, and the hooks build needs
`git`.

The source tree is only read. The build uses the tree's own release flags
(`cmake/DefaultBuildFlags.cmake`), with the JIT and the GDB stub compiled in and never enabled,
and OpenGL off.

A second build with `-DREFCORE_HOOKS=ON` adds `trace`, the event log, the oracle log
(`run --oracle` and `replay`), the [boundary stream](STREAM.md) (`run --stream`, `join`,
`quirks`, `cases` and `pictures`) and the `audioraw`, `events` and `insns` hashes. It applies
`patches/` to a copy of the core inside the build directory. Use a separate build directory, and
keep benchmarks on the plain build.

## Use

```
refcore <run|bench|profile|mem|dumpstate|trace|replay|join|quirks|cases|pictures> --rom FILE [options]
```

| Option | Meaning |
|---|---|
| `--save FILE` | Cart save to start from. Read only; a savestate replaces its contents. |
| `--state FILE` | Savestate to load, plain or gzip-compressed. Without it the game starts from direct boot. |
| `--input FILE` | Input script. Without it no key is pressed. |
| `--frames N` | Frames to run (default 60). |
| `--out FILE` | Output file (default stdout). |
| `--threaded-3d` | Run the software rasteriser on its own thread. Default is one thread. |
| `--rtc 'YYYY-MM-DD hh:mm:ss'` | Real-time clock at boot (default `2000-01-01 00:00:00`). |
| `--audio-rate HZ` | Host output rate of the resampled audio (default 48000). |
| `--audio-bits 16\|10` | Output bit depth (default 16). |
| `--verbose` | Show core log messages. |

A failure prints a message to stderr and exits non-zero. Nothing is written to the ROM, save or
state files.

A new console's SPU always produces 16-bit output, whatever `NDSArgs::BitDepth` says. The stock
frontend switches to 10-bit on a DS only when it re-applies settings to an existing console;
`--audio-bits 10` matches that case. Only the output samples change.

## Input script

One entry per line, `frame keymask [touch x y]`, frames ascending, `#` starts a comment. An entry
holds until the next one. Frame 0 is the first frame run, whatever state was loaded.

`keymask` uses the melonDS key bits, active low (0 means pressed), so `0xFFF` is nothing pressed:

| bit | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| key | A | B | Select | Start | Right | Left | Up | Down | R | L | X | Y |

`touch x y` presses the bottom screen at pixel x 0-255, y 0-191. A line without it releases the
screen. See [examples/input.txt](examples/input.txt).

## Start state and determinism

Another core must start the same way to match:

1. One state per process. Never load a state into a console that has already run.
2. Construct the console with every C++ allocation zero-filled (`src/heap.cpp`), because some
   members have no initialiser. Then reset, attach the cart, reset, direct boot, set the RTC,
   start.
3. Zero the divider and square-root operand and result registers. `NDS::Reset()` leaves them
   alone and savestates do not store them.
4. Load the state.

Also fixed:

- The RTC is fixed, `Platform` time comes from the emulated clock, the microphone is silent, no
  local file is opened, and save and firmware writes are dropped.
- Firmware is not part of a savestate. It is generated with FreeBIOS and fixed user settings
  (name `melonDS`, English, colour 0, birthday 1/1, default MAC, no Wi-Fi settings file). The
  output carries its SHA-256.
- The three padding bytes of each 3D command FIFO entry are zeroed before every save.
- A ROM that does not match the state is a load failure.

The `# start` line of `run` output, and `start` in `dumpstate`'s `regs.txt`, record what the
state does not carry: the divider and square-root registers (0), the key register
(`0x007F03FF`) and the specular reciprocal table (0). `REFCORE_HEAP_FILL=<byte>` fills new
allocations with that byte instead of zero, to check that no output depends on another
uninitialised member.

After a load, two things differ from running on from the frame where the state was taken. The
first frame's 3D layer can differ, because the rendered image is not saved. Resampled audio
differs, because the resampler state is not saved; the mixer's samples (`audioraw`) do not.

## `run`: per-frame records

Tab-separated. Lines starting with `#` are comments; the header line starts with `frame`. The
columns, their hashes and the group names are in the [protocol](../judge/PROTOCOL.md#run).

- `--hash LIST` takes comma-separated groups. The default `all` is every group except `state`,
  `events` and `insns`, and includes `audioraw` only in a hooks build. `none` leaves only counters
  and timestamps.
- The `io` registers are those listed by `IoList()` and `CollectIO()` in `src/record.cpp`.
- With `--threaded-3d` the `state` hash is refused, because saving a state interrupts the render
  thread.
- `--final-state-hash` appends `# final_state <xxh64> <length>`. `--final-state FILE` writes that
  savestate.

## `dumpstate`

`refcore dumpstate ... --at N --dir DIR` runs N frames and writes the main, shared, ARM7, ITCM
and DTCM memories, VRAM banks, palette, OAM, both framebuffers and the last frame's audio as
`.bin` files, `firmware.bin`, `regs.txt` (all registers including banked), `io.tsv`, and last
`state.mln`.

## `trace` (hooks build)

```
refcore trace ... --from A --to B [--unit insn|cycle|frame] [--cpu 9|7|both] [--text] [--events FILE]
```

Records the half-open window [A, B) for each traced CPU. `insn` (the default) counts
instructions per CPU since the start of the run, `cycle` counts that CPU's cycles since the
start of the run, `frame` counts frames. `--frames` bounds the run. Exit status 3 means the
window was not finished.

The binary records and the event log are in the protocol: [trace](../judge/PROTOCOL.md#trace),
[event log](../judge/PROTOCOL.md#event-log). `--text` writes one line per instruction instead:
`index cpu timestamp pc opcode r0..r15 cpsr`. `--events FILE` logs while the window is open.

Without `REFCORE_HOOKS` none of this is compiled. With it, an idle hook costs a null-pointer
test.

## Oracle log: `run --oracle` and `replay` (hooks build)

The oracle log records what a core made of only the two CPUs, their memories and the access
timing cannot work out for itself. With the log and the start state, such a core runs whole
frames and reaches the same per-frame [`insns` hashes](../judge/PROTOCOL.md#run). `replay` is
that core, built from this one: it loads the state, fills the device state with junk, never steps
the scheduler or a device, and only calls the two `Execute()` functions, one turn at a time, as
the log says.

```sh
refcore run    ... --state S --frames 90 --oracle LOG [--oracle-from 30 --oracle-start START]
refcore replay ... --state START --frames 60 --oracle LOG [--no-check] [--out FILE]
```

`--oracle` logs frames from `--oracle-from` (default 0) up to `--frames`. `--oracle-start` writes
the savestate at the first logged frame. Give it whenever that frame is not the state `run`
loaded (a later window, or a start from direct boot). `replay` takes the usual `--rom` and
`--save`, runs `--frames` logged frames and writes one line per frame with the CPU columns of
`run`, the `mainram`, `swram`, `wram7`, `itcm` and `dtcm` hashes and the `insns` hashes.

`replay` compares, as it goes, every access address, width and CPU timestamp, every value
written, and each turn's timestamps and instruction count. `--no-check` turns these comparisons
off and leaves only the order of records, so that the hashes alone decide.

| `replay` exit | Meaning |
|---|---|
| 4 | The replay diverged. The message names the record. |
| 3 | The log holds fewer frames than asked. |
| 2 | Wrong usage, or a build without hooks. |
| 1 | Anything else. |

### What the replaying core has, and what the log carries

The core takes main RAM, shared WRAM, ARM7 WRAM, ITCM, DTCM, both BIOS images, CP15, the CPU
registers and the access timing tables from the start state, and keeps them itself. An access is
local, and not logged, when its address is in `0x02000000-0x03FFFFFF`, or when it is a read of
the BIOS (ARM9 `0xFFFF0000-0xFFFF0FFF`, ARM7 below `0x4000`). The TCMs never reach the bus.
Every other access by a CPU (IO registers, palette, VRAM, OAM, cart and GBA slot, unmapped
addresses) is logged.

What a device does with a write is not modelled: replay checks the address, width, value and time
of the write and drops it.

### Format

Little-endian. A 40-byte header, then 24-byte records.

| Header offset | Type | Field |
|---|---|---|
| 0 | char[8] | `RCORLOG1` |
| 8 | u32 | record size, 24 |
| 12 | u32 | version, 1 |
| 16 | u64 | number of the first logged frame |
| 24 | u64[2] | instructions each CPU had executed before it (the indices used by the `insns` hash) |

| Record offset | Type | Field |
|---|---|---|
| 0 | u8 | kind |
| 1 | u8 | CPU: 0 ARM9, 1 ARM7 |
| 2 | u8 | `arg` |
| 3 | u8 | `flags` |
| 4 | u32 | `addr` |
| 8 | u64 | `ts` |
| 16 | u64 | `val` |

A turn is one `Execute()` call of one CPU. Records appear in the order things happen.

| Kind | | `arg` | `addr` | `ts` | `val` |
|---|---|---|---|---|---|
| 1 | TURN | `Halted` at entry | | CPU timestamp at entry | the turn's end time (`ARM9Target` or `ARM7Target`) |
| 2 | END | | instructions executed in the turn | CPU timestamp at exit | |
| 3 | READ | width in bits | address | CPU timestamp at the access | value returned |
| 4 | WRITE | width in bits | address | CPU timestamp at the access | value written |
| 5 | SET | field | | as the access it follows | new value |
| 6 | RAMW | width in bits | address | system timestamp | value |
| 7 | FRAME | | frame number | system timestamp at the frame's end | |

CPU timestamps are in that CPU's clock: ARM9 cycles for CPU 0 (two per system cycle on a DS),
system cycles for CPU 1. The `ts` of READ and WRITE is the timestamp before the running
instruction's cycles are added, so several accesses of one instruction can share it.

When each record takes effect:

- TURN starts a turn. `flags` bit 0 is the CPU's IRQ line, bit 1 says a halted CPU is woken by a
  pending interrupt, bit 2 is IME, bit 3 says the entry timestamp differs from where this CPU's
  last logged turn ended (the first turn of a CPU, or after skipped turns): replay must set it,
  and otherwise only compares it. `Halted`, the IRQ line, the wake-up, IME and the end time are
  set before the CPU runs. This is the only way an interrupt raised by a device reaches the CPU,
  at the same point as in the full core, where devices run only between turns.
- READ answers the read at this place in the instruction stream. WRITE matches the write there.
- SET follows its READ or WRITE and takes effect immediately after that access: something the
  access changed that the CPU then sees. Fields: 1 IRQ line, 2 `Halted`, 3 the turn's end time,
  4 CPU timestamp, 5 `WRAMCNT`, 6 `EXMEMCNT` (both copies, ARM9 in the low half),
  7 `WIFIWAITCNT`, 8 `POWCNT2`, 9 ARM7 BIOS protection. The CPU is the one that made the access.
- RAMW is a write to main, shared or ARM7 RAM by something other than a CPU instruction (DMA,
  sound capture). It takes effect at its place in the stream: between turns, or, when it follows
  an access record, as part of that access. `CPU` names the bus used.
- FRAME ends a frame. Its hashes are taken here.

A turn that can do nothing is not logged: a halted CPU that nothing wakes, or one already at its
end time. It only moves that CPU's timestamp, which the next TURN record states.

Device state that changes what a later access returns needs no record, because the access itself
carries the value.

The hooks around the accesses are overrides of the console's virtual bus functions, in
`src/oracle.cpp`. Only the turn boundaries need a patch.

### Size and limits

A frame of play takes 130 to 700 KB and a frame of the boot sequence up to 1 MB. DS mode only.
Sleep mode and closing the lid are not handled. Cheat codes (`AREngine`) write RAM from inside an
IRQ entry, which `replay` does not expect; `refcore` never loads any. A core without the
direct-boot code needs the state its window starts from: give `--oracle-start` for a log that
begins at boot.

## `bench`, `profile`, `mem`

All three print JSON.

- `bench` loads, runs `--warmup N` frames, then measures `--frames N` frames with no hashing:
  time, user-mode instructions and cycles (`perf_event_open`, works with `perf_event_paranoid`
  2), memory, start-up time and load average.
- `profile` samples the program counter every `--cycles-per-sample` user cycles (single-threaded
  only) and groups the samples by subsystem. Inlined code counts towards its caller, so the groups
  are approximate.
- `mem` reports RSS and PSS, malloc totals and the sizes of the console's parts after `--frames`
  frames.

## Scripts

They need Python 3 and nothing else.

`scripts/determinism.py` runs each state in separate processes and requires byte-identical `run`
output: the first build twice, the second time with `MALLOC_PERTURB_` set, and every further
build once. `--threaded` adds a threaded-renderer run.

```sh
tools/refcore/scripts/determinism.py --bin ref=.work/refcore-build/refcore \
    --rom ROM --save SAVE --input tools/refcore/examples/input.txt \
    --frames 600 --threaded --jobs 3 --work .work/determinism --out table.md STATE...
```

`scripts/bench.py` runs `bench` interleaved over states and builds and writes medians, spread,
paired ratios and machine load.

```sh
tools/refcore/scripts/bench.py --bin ref=.work/refcore-build/refcore \
    --bin 'mt=.work/refcore-build/refcore --threaded-3d' \
    --rom ROM --save SAVE --state A --state B --state C --repeats 5 --out bench.json
```

`scripts/oracle.py` checks the oracle log of a hooks build. For each case, `STATE[,INPUT]` or
`boot[,INPUT]`, it runs with recording off and on (every hash must be byte-identical), replays the
log and compares. Then, on the first case, it changes one logged value or timestamp at a time and
requires the replay to notice, both with its own checks and with `--no-check`. It prints `PASS`
or `FAIL`.

```sh
tools/refcore/scripts/oracle.py --bin .work/refcore-hooks/refcore --rom ROM --save SAVE \
    --frames 60 --jobs 2 --work .work/oracle A.mln,tools/refcore/examples/input.txt B.mln boot
```

`scripts/stream.py` checks the boundary stream, with cases given the same way.
`scripts/streamdiff.py` names the first difference between two streams, and `scripts/quirks.py`
counts scheduler quirks in them. [STREAM.md](STREAM.md) has the commands.

## Patches

Against the commit above. Each only observes, states its reason in its first line, and is
compiled only with `REFCORE_HOOKS=ON`.

| Patch | Adds |
|---|---|
| `0001-instruction-trace-hook` | A call before each instruction and at IRQ entry. |
| `0002-event-hooks` | IRQ requests, scheduler dispatch, IO writes, DMA starts. |
| `0003-raw-audio-hook` | The mixer's samples before resampling. |
| `0004-turn-hooks` | Entry to and exit from each CPU's `Execute()`, for the oracle log. |
| `0005-boundary-hooks` | Every call between the CPUs, the scheduler and the devices, for the boundary stream. |
| `0006-capture-lines` | The lines display capture writes, for the boundary stream. |
| `0007-picture-records` | Geometry commands, polygons, views and 3D, sprite, 2D and screen lines, for the boundary stream. |
