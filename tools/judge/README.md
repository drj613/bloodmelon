# judge

A lockstep comparer. It runs two emulator programs from the same savestate and input, finds the first frame where they differ, and narrows that frame down to an instruction, event, pixel, sample or memory range. It is written in Blood (tested with 0.0.22) and it is test tooling.

Either side can be any program that implements [PROTOCOL.md](PROTOCOL.md). [`refcore`](../refcore/README.md) is the reference side and needs its hooks build.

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

Stdout carries a JSON report and stderr a one-line summary. `suite` also prints a table.

| Exit | Meaning |
|---|---|
| 0 | No difference in the compared columns. |
| 1 | Difference. |
| 2 | Usage error. |
| 3 | An emulator crashed, stalled, timed out or broke the protocol. Never a pass. |

`--columns` limits the column groups. The report lists what was left out in `groups_not_compared`. Comparing a program with itself needs `--self-match`.

## Bisect verdicts

| Verdict | What you get |
|---|---|
| `instruction` | CPU, instruction index, address, opcode, registers before and after on both sides, the instructions around it, and the other CPU's first difference. |
| `event` | The first differing IRQ, DMA start, scheduler event or IO write. |
| `memory` | Address range, plus the last DMA or IO write that covers it. |
| `state` | A register or savestate section that no instruction or event explains. |
| `pixel`, `sample` | Screen, position and both values. The report says whether CPU and memory still match. |
| `unlocated` | The columns differ but dumps or traces do not reproduce it. Usually a side is not deterministic. |
| `failure` | A side failed, or its `trace` or `dumpstate` is not the execution its `run` reported. |

When both CPUs differ, the one whose difference shows first comes first. That is not always the instruction that started first, because a CPU can halt for most of a frame inside one instruction.

## What it compares

CPU registers including banked ones, main RAM, shared WRAM, ARM7 WRAM, both TCMs, VRAM, palette, OAM, IO registers, both framebuffers, resampled and raw audio, timestamps, a hash of every instruction and every event, the whole melonDS savestate (`state`), and what the savestate omits (`unsaved`: divider and square root registers, key input, specular table, firmware).

The `state` column is what covers the 3D geometry engine, sound channels, Wi-Fi, SPI, RTC, cart and save memory, DMA, timers, CP15 and the scheduler queue.

## Blind spots

- State, memory, video and audio are compared at frame ends. A wrong value that is repaired within the frame is seen only if it reaches a register, an event, a pixel or a sample.
- When no instruction or event shows the difference, `bisect` names the range, register or savestate section, and not the write that caused it.
- `bisect` traces the differing frame and at most the one before. A cause further back, in a column you left out, is reported as "already different".
- A bug that both sides have is invisible. Two different files that wrap the same emulator pass the same-program check.
- `state` needs byte-identical melonDS savestates. A core that cannot write them has to use `--columns`, and loses the list in the previous section.
- `refcore` zero-fills its heap, so a read of uninitialised memory usually reads zero on both sides. Set `REFCORE_HEAP_FILL` on one side to provoke it.
- No column holds these: ARM code and data cycle tables (rebuilt on load, visible through timestamps), renderer depth, attribute and stencil buffers, the texture cache and 2D mosaic tables (visible through pixels and display capture), the resampler's buffer (visible through audio), the Wi-Fi access point's counters and packet buffers (visible through what they write), the GBA slot's open-bus decay, and the cart's KEY1 buffer (used during boot only).

## Tests

```sh
tools/judge/tests/run.py .work/judge/bin/judge [NAME_FILTER]
```

52 cases against `tests/fake.py`, a small stand-in emulator that can be told to misbehave. No ROM needed. Most cases are ways a comparer could wrongly say "match": short or empty output, a hash of no data, a column missing on both sides, both sides crashing alike, a stalled child, a truncated trace, a stale event log left by an earlier run, or a program compared with itself.

## Planted faults

`faults/*.patch` each break the reference core in one way. `faults/build.sh BUILD_DIR OUT_DIR` builds one binary per patch, incrementally, from a `refcore` hooks build. Each was bisected against the clean build over 600 frames.

| # | Fault | Found | Frame | What `bisect` named | True cause? |
|---|---|---|---|---|---|
| 01 | ARM CMP carry wrong once | yes | 0 | the CMP, CPSR differs | yes |
| 02 | Thumb ADD takes one extra cycle once | yes | 30 | the ADD, timestamp differs | yes |
| 03 | ARM7 ADD gives a wrong sum once | yes | 26 | the ADD, one register differs | yes |
| 04 | One DMA word not written | yes | 5 | memory range in OAM and the DMA that covers it | yes, the DMA and not the word |
| 05 | ARM7 tick timer gains one count once | yes | 149 | first load of that timer's counter | first instruction affected |
| 06 | Two scheduler events swap order | yes | 0 | the two events | yes |
| 07 | One 2D pixel wrong | yes | 39 | that pixel | yes |
| 08 | One 3D pixel wrong | yes | 285 | that pixel | yes |
| 09 | VRAM bank mapped to the wrong slot once | yes | 9 | GPU savestate section | right unit and frame, not the VRAMCNT write |
| 10 | One audio mixer sample wrong | yes | 36 | that raw sample | yes |
| 11 | ARM7 gets a stale IPC FIFO word once | yes | 538 | the load from the FIFO | yes |
| 12 | One divide gives a wrong quotient | yes | 94 | the divider result register | yes |
| 13 | Divide reads uninitialised memory | with heap fill | 94 | the divider result register | right register, not "uninitialised" |
| 14 | QDSUB wrong, never executed | no difference | | nothing | yes |
| 15 | One 4x4 matrix product slightly wrong | yes | 369 | 3D savestate section | right unit and frame |
| 16 | One ADPCM step off by one | yes | 1 | sound savestate section, and the first wrong raw sample | right unit and frame |
| 17 | QADD never sets the Q flag | not reached in 300 frames | | nothing | found by the [test ROMs](../testroms/README.md) (rockwrestler QADD) |

Notes.

- Faults 15 to 17 were planted by the reviewer after the judge was finished. The first version of 15 changed the 4x3 product, which the tested game never uses; nothing fired and the judge reported no difference.
- The test states are not in this repository. Fault 02 never fires in some of them, and fault 11 did not fire within 600 frames from any state tried, so it runs from direct boot.
- Fault 03 first targeted a Thumb ADD the ARM7 never ran in the tested frames. It now targets the ARM form.
- Fault 05 first nudged a one-shot timer that the handler restarts. Every instruction and event stayed identical for 600 frames, so "no difference" was the right answer. It now nudges a free-running timer.
- Fault 13 gives no difference without `REFCORE_HEAP_FILL`, as expected from the zero-filled heap.
- With the unchanged build on both sides, three states matched for 600 frames with all column groups.

## Memory

`compare` streams one frame at a time. The judge's own peak RSS was 5.4 MB at 60 frames, 5.3 MB at 600 and 5.4 MB at 3,000, not counting the two emulators. `bisect` peaked at 45 MB, most of it the trace window of 150,000 records.
