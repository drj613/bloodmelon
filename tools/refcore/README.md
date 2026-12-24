# refcore

The melonDS core, headless and deterministic: no Qt, no Lua, software renderer only. It is the reference side of a lockstep comparer and the C++ baseline for benchmarks. It is test tooling; none of it ships in the new core.

You supply the melonDS source tree, the ROM, the save and the savestates. None of them are in this repository.

## Build

The target core is upstream melonDS commit `94f9bf534cdd1e8f89232607241aef6ca9f23882` (savestate version 14.0).

```sh
git clone https://github.com/melonDS-emu/melonDS && git -C melonDS checkout 94f9bf5
cmake -S tools/refcore -B .work/refcore-build -DMELONDS_SRC=$PWD/melonDS
cmake --build .work/refcore-build -j4
```

Needs GCC, CMake, make and zlib; `profile` also needs `nm`, and the hooks build needs `git`. Linux only.

The source tree is only read. The build uses the tree's own release flags (`cmake/DefaultBuildFlags.cmake`), with the JIT and the GDB stub compiled in and never enabled, and OpenGL off.

A second build with `-DREFCORE_HOOKS=ON` adds `trace`, the event log and the `audioraw` hash. It applies `patches/` to a copy of the core inside the build directory. Use a separate build directory, and keep benchmarks on the plain build.

## Use

```
refcore <run|bench|profile|mem|dumpstate|trace> --rom FILE [options]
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
| `--audio-bits 16\|10` | Output bit depth (default 16, see below). |
| `--verbose` | Show core log messages. |

A failure prints one line to stderr and exits non-zero. Nothing is ever written to the ROM, save or state files.

## Input script

One entry per line, `frame keymask [touch x y]`, frames ascending, `#` starts a comment. An entry holds until the next one. Frame 0 is the first frame the harness runs, whatever state was loaded.

`keymask` uses the melonDS key bits, **active low** (0 means pressed), so `0xFFF` is nothing pressed:

| bit | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| key | A | B | Select | Start | Right | Left | Up | Down | R | L | X | Y |

`touch x y` presses the bottom screen at pixel x 0-255, y 0-191. A line without it releases the screen. See `examples/input.txt`.

## Start state and determinism

Another core must start the same way to match, so this is the canonical load procedure:

1. One state per process. Never load a state into a console that has already run.
2. Construct the console with every C++ allocation zero-filled (`src/heap.cpp`), then reset, attach the cart, reset, direct boot, set the RTC, start.
3. Zero the divider and square-root operand and result registers.
4. Load the state.

The `# start` line of `run` output, and `start` in `dumpstate`'s `regs.txt`, record what the state does not carry: the divider and square-root registers (0), the key register (`0x007F03FF`) and the specular reciprocal table (0).

Why the pins exist:

| Source of variation | Pin |
|---|---|
| `NDS::Reset()` leaves the divider and square-root operands and results alone, and savestates do not store them. A game that reads them copies heap contents into main RAM. | Zeroed (step 3). |
| Other members without an initialiser, for example the rasteriser's `FrameIdentical`, which the render thread can read before any frame has set it. | Zeroed heap (step 2). |
| 3D command FIFO entries have three padding bytes that savestates copy raw, so saved bytes carry stack contents. | Padding zeroed before every save. |
| Host clock, microphone, config files, network. | The RTC is fixed; `Platform` time comes from the emulated clock; the microphone is silent; no local file is opened; save and firmware writes are dropped. |
| Firmware is not part of a savestate. | Generated firmware with fixed user settings (name `melonDS`, English, colour 0, birthday 1/1, default MAC, no Wi-Fi settings file), FreeBIOS. Its SHA-256 is in the output. |
| The core skips the cart section without an error if the ROM does not match the state. | Reported as a load failure. |

`REFCORE_HEAP_FILL=<byte>` fills new allocations with that byte instead of zero, to check that no output depends on another uninitialised member.

Behaviour to expect from a load, compared with running on from the frame where the state was taken:

- The first frame's 3D layer can differ. The rendered 3D image is not saved, so a fresh process shows an empty layer until the first 3D frame is drawn, and the load also clears the copies of texture memory.
- Resampled audio differs, because the resampler state is not saved. The mixer's own samples (`audioraw`) do not.

**Audio bit depth.** A newly constructed SPU always produces 16-bit output, whatever `NDSArgs::BitDepth` says. The stock frontend switches to 10-bit on a DS only when it re-applies settings to an existing console. `--audio-bits 10` matches that case. Only the output samples change.

**Threads.** With `--threaded-3d` the `state` hash is refused, because saving a state interrupts the render thread.

## `run`: per-frame records

Tab-separated. Lines starting with `#` are comments; the header line starts with `frame`.

| Column | Meaning |
|---|---|
| `frame` | Frames run by the harness, from 0. |
| `nds_frame`, `lag`, `lines` | `NumFrames`, `LagFrameFlag`, `RunFrame()`'s return value. |
| `arm9_ts`, `arm7_ts`, `sys_ts` | CPU timestamps and the system timestamp (cycles). |
| `armN_r15`, `armN_cpsr` | Raw values. |
| `armN_regs` | xxh64 of R0-R15 followed by CPSR (17 words). |
| `armN_bank` | xxh64 of `R_FIQ[8]`, `R_SVC[3]`, `R_ABT[3]`, `R_IRQ[3]`, `R_UND[3]`. |

The remaining columns depend on `--hash` (comma-separated, default `all`). All hashes are xxh64 with seed 0.

| Group | Bytes hashed |
|---|---|
| `cpu` | The eight CPU columns above. |
| `mainram` | Main RAM, `MainRAMMask + 1` bytes. |
| `swram`, `wram7` | Shared and ARM7 work RAM. |
| `itcm`, `dtcm` | The physical tightly-coupled memories. |
| `vram` | Banks A to I in order. |
| `palette`, `oam` | Both engines. |
| `io` | IO-visible state: side-effect-free registers read through the core's IO path, then IME/IE/IF, key input, CPU stop bits and the eight timers from members. The list is `IoList()` and `CollectIO()` in `src/record.cpp`; `dumpstate` writes it with names to `io.tsv`. |
| `fb` | `fb_top`, `fb_bottom`: 256x192 BGRA after the frame. |
| `audio` | Sample count and hash of the resampled stereo output. |
| `audioraw` | Same for the mixer's samples before resampling (hooks build). |
| `state` | The whole savestate. Not part of `all`; slower. |
| `none` | No hashes, only counters and timestamps. |

`--final-state-hash` appends `# final_state <xxh64> <length>`; `--final-state FILE` writes that savestate.

## `dumpstate`

`refcore dumpstate ... --at N --dir DIR` runs N frames and writes the main, shared, ARM7, ITCM and DTCM memories, VRAM banks, palette, OAM, both framebuffers and the last frame's audio as `.bin` files, `firmware.bin`, `regs.txt` (all registers including banked), `io.tsv`, and last `state.mln`.

## `trace` (hooks build)

`refcore trace ... --from A --to B [--unit insn|cycle] [--cpu 9|7|both] [--text] [--events FILE]` records the half-open window [A, B) for each traced CPU. `insn` counts instructions per CPU since the start of the run; `cycle` counts that CPU's cycles since the start of the run. `--frames` bounds the run; exit status 3 means the window was not finished.

Binary output is little-endian: the 8 bytes `RCTRACE1`, u32 record size (96), u32 0, then records:

| Offset | Type | Field |
|---|---|---|
| 0 | u64 | instruction index of this CPU |
| 8 | u64 | CPU timestamp |
| 16 | u32 | address of the instruction |
| 20 | u32 | opcode (low 16 bits in Thumb) |
| 24 | u32[16] | R0-R15 before execution (R15 as the instruction sees it) |
| 88 | u32 | CPSR |
| 92 | u8 | CPU, 9 or 7 |
| 93 | u8 | 1 if Thumb |
| 94 | u16 | 0 |

`--text` writes one line per instruction instead: `index cpu timestamp pc opcode r0..r15 cpsr`. An instruction whose condition fails is still recorded.

`--events FILE` logs, while the window is open: `arm9_insns arm7_insns sys_ts kind a b c d`. CPU numbers are 0 for ARM9, 1 for ARM7.

| kind | a | b | c | d |
|---|---|---|---|---|
| `irq_set` | cpu | IRQ number | | |
| `irq_taken` | cpu | R15 at entry | | |
| `dma_start` | cpu<<8 \| channel | source | destination | control |
| `scheduler` | event id | function id | parameter | |
| `io_write` | cpu<<8 \| width in bits | address | value | |

Without `REFCORE_HOOKS` none of this is compiled. With it, an idle hook costs a null-pointer test.

## `bench`, `profile`, `mem`

All three print JSON.

`bench` loads, runs `--warmup N` frames, then measures `--frames N` frames with no hashing: wall, user and system time; user-mode instructions and cycles from `perf_event_open` (works with `perf_event_paranoid` 2); IPC and average clock; peak RSS, PSS and RSS; start-up and state-load time; load average before and after.

`profile` samples the program counter every `--cycles-per-sample` user cycles (single-threaded only) and groups symbols into `arm9_interpreter`, `arm7_interpreter`, `memory_access_arm9`, `memory_access_arm7`, `gpu2d`, `gpu3d_geometry`, `gpu3d_raster`, `gpu_other`, `spu`, `dma_timers_scheduler`, `other` and one bucket per shared library. Shared code is split between the CPUs by which one was current at the sample. Inlined code counts towards its caller, so treat the buckets as approximate.

`mem` reports what the process uses after `--frames` frames: RSS and PSS by kind of mapping, malloc totals, `sizeof` of the console object and its members (reserved), how much of the largest of them is resident, emulated RAM, renderer and cart sizes.

## Scripts

Both need Python 3 and nothing else.

`scripts/determinism.py` runs each state in separate processes and requires byte-identical `run` output: the first build twice, the second time with `MALLOC_PERTURB_` set, and every further build once. `--threaded` adds a threaded-renderer run.

```sh
tools/refcore/scripts/determinism.py --bin ref=.work/refcore-build/refcore \
    --rom ROM --save SAVE --input tools/refcore/examples/input.txt \
    --frames 600 --threaded --jobs 3 --work .work/determinism --out table.md STATE...
```

`scripts/bench.py` runs `bench` interleaved over states and builds and writes medians, spread, paired ratios and machine load.

```sh
tools/refcore/scripts/bench.py --bin ref=.work/refcore-build/refcore \
    --bin 'mt=.work/refcore-build/refcore --threaded-3d' \
    --rom ROM --save SAVE --state A --state B --state C --repeats 5 --out bench.json
```

## Patches

Against the commit above. Each only observes, each states its reason in its first line, and all are compiled only with `REFCORE_HOOKS=ON`.

| Patch | Adds |
|---|---|
| `0001-instruction-trace-hook` | A call before each instruction and at IRQ entry. |
| `0002-event-hooks` | IRQ requests, scheduler dispatch, IO writes, DMA starts. |
| `0003-raw-audio-hook` | The mixer's samples before resampling. |
