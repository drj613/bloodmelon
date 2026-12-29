# judge

A lockstep comparer. It runs two emulator programs from the same savestate and input, finds the
first frame where they differ, and narrows that frame down to an instruction, event, pixel,
sample or memory range. It is test tooling written in Blood (tested with 0.0.26).

Either side can be any program that implements [PROTOCOL.md](PROTOCOL.md).
[`refcore`](../refcore/README.md), built with its hooks, is the reference side.
Use [judged](../../core/README.md#judged) for the Blood core, passing `--b-arg --bios --b-arg BIOSDIR`.

## Build

```sh
cd tools/judge
blood build --release -o ../../.work/judge/bin/judge
```

## Use

```sh
# Stop at the first differing frame.
judge compare --a ./refcore --b ./newcore --rom game.nds --state s.mln --input keys.txt --frames 600

# Narrow that frame down. Dumps and event logs go to --work.
judge bisect --a ./refcore --b ./newcore --rom game.nds --state s.mln --frames 600 --work /some/dir

# Many states. --jobs is the number of comparisons at once, two emulators each.
judge suite --a ./refcore --b ./newcore --rom game.nds --frames 600 --jobs 2 STATE...
```

`judge` with no arguments lists every option. Stdout carries a JSON report and stderr a one-line
summary; `suite` adds a table there.

| Exit | Meaning |
|---|---|
| 0 | No difference in the compared columns. |
| 1 | Difference. |
| 2 | Usage error. |
| 3 | An emulator crashed, stalled, timed out or broke the protocol. Never a pass. |

`--columns` limits the column groups, and the report lists the rest in `groups_not_compared`.
Comparing a program with itself needs `--self-match`.

## Bisect verdicts

| Verdict | What you get |
|---|---|
| `instruction` | CPU, instruction index, address, opcode, registers before and after on both sides, the instructions around it, and the other CPU's first difference. |
| `event` | The first differing IRQ, DMA start, scheduler event or IO write. |
| `memory` | Address range, and the last DMA or IO write that covers it. |
| `state` | A register or savestate section that no instruction or event explains. |
| `pixel`, `sample` | Screen, position and both values. The report says whether CPU and memory still match. |
| `unlocated` | The columns differ but dumps and traces do not reproduce it. Usually a side is not deterministic. |
| `failure` | A side failed, or its `trace` or `dumpstate` is not the execution its `run` reported. |
| `no_difference` | Nothing differs. |

When both CPUs differ, the report puts first the one whose difference shows first. That is not
always the instruction that started first, because a CPU can halt for most of a frame inside one
instruction.

## What it compares

CPU registers including banked ones, all RAM and video memory, IO registers, both screens,
resampled and raw audio, timestamps, every instruction and event, the whole melonDS savestate
(`state`), and what the savestate omits (`unsaved`: divider and square root registers, key input,
specular table, firmware). The 3D geometry engine, sound channels, Wi-Fi, SPI, RTC, cart and save
memory, DMA, timers, CP15 and the scheduler queue are covered only by `state`.

## Blind spots

- State, memory, video and audio are compared at frame ends. A wrong value repaired within the
  frame is seen only if it reaches a register, event, pixel or sample.
- When no instruction or event shows the difference, `bisect` names the range, register or
  savestate section, not the write that caused it.
- `bisect` traces the differing frame and at most the one before. A cause further back, in a
  column you left out, is reported as "already different".
- A bug that both sides have is invisible. Two files that wrap the same emulator pass the
  same-program check.
- `state` needs byte-identical melonDS savestates. A core that cannot write them has to use
  `--columns` and loses that coverage.
- `refcore` zero-fills its heap, so a read of uninitialised memory usually reads zero on both
  sides. Set `REFCORE_HEAP_FILL` on one side to provoke it.
- No column holds ARM cycle tables, renderer depth, attribute and stencil buffers, the texture
  cache, 2D mosaic tables, the resampler's buffer, the Wi-Fi access point's counters and packet
  buffers, the GBA slot's open-bus decay, or the cart's KEY1 buffer. All but the last two show up
  later through timestamps, pixels, audio or writes.

## Tests

```sh
tools/judge/tests/run.py .work/judge/bin/judge [NAME_FILTER]
```

52 cases run against `tests/fake.py`, a stand-in emulator that can be told to misbehave. No ROM
is needed. Most cases are ways a comparer could wrongly say "match", such as empty output, a
missing column or a truncated trace.

Compare the [Blood adapter](../../core/README.md#judged) directly with the reference
using a hooks build of `refcore`. The test checks the runs byte for byte, including
the dump at frame zero and the output and exit status of a trace cut short.
Omit `--state` for direct boot and `--save` for a ROM without a save.

```sh
python3 tools/judge/tests/adapter.py --ref ./refcore --core ./judged --bios BIOSDIR \
    --rom game.nds --save game.sav --state s.mln
```

## Planted faults

Each of `faults/*.patch` breaks the reference core in one way. `faults/build.sh BUILD_DIR OUT_DIR`
builds one binary per patch from a `refcore` hooks build. Bisected against the clean build over
600 frames:

| Faults | What `bisect` named |
|---|---|
| 01, 02, 03, 06, 07, 08, 10, 11, 12 | The true cause: instruction, event, pixel, sample or register. |
| 04 | The missing DMA word's memory range and the DMA, not the word. |
| 05 | The first instruction affected, not the timer change. |
| 09, 15, 16 | The right unit and frame (savestate section), not the write. |
| 13 | The right register, not "uninitialised memory". Needs `REFCORE_HEAP_FILL`. |
| 14 | Nothing, correctly: the broken instruction never runs. |
| 17 | Nothing within 300 frames. The [test ROMs](../testroms/README.md) find it. |

The unchanged build on both sides matches for 600 frames with all column groups on three states.
The test states are not in this repository. Fault 02 never fires in some of them, and fault 11
runs from direct boot.
