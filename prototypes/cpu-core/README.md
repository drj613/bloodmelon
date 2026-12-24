# CPU core: borrowed memory, execute hooks, rederive

Line A of [`../cpu-tight`](../cpu-tight/README.md) (the fetch-and-decode loop), with three changes a core
inside a host needs:

1. the emulated memory is lent by the caller instead of being part of the core's state;
2. execute hooks: stop before the instruction at a given address runs;
3. `rederive`: one function that rebuilds everything the core derives and caches, as a way to look for
   missed invalidations.

`make.py` generates the package from `../cpu-tight` and then changes it (`layout.py`, `hooks.py`), so there is
one copy of the instruction code. GPL-3.0-or-later, like what it is generated from.

## Build

```sh
cd prototypes/cpu-core
./make.py /tmp/e --layout e --hooks
(cd /tmp/e && BLOOD_QUERY_V2_COLD=1 blood build --release --lto thin -o /tmp/cpu-e)
```

Costs below are per guest instruction, on an Intel i7-8565U with Blood 0.0.22, over four recorded cases:
three of a game in play and one of it booting. The recordings are not in this repository.

## Borrowed memory

| tag | the emulated memory is | cost over line A: x86 instructions / cycles, in game |
|---|---|---|
| `a` | part of the core's state (line A as it was) | 0 / 0 |
| `e` | one typed `@repr(C)` struct holding a fixed array, borrowed | -0.4 to -0.1 / +0.2 to +0.4 |
| `bq` | one `[u8]`, its length stated once at the entry | +5.6 to +6.2 / +2.1 to +2.9 |
| `b` | the same, with `requires` on every function | +13 to +15 / +10 to +11 |
| `dq` | five `[u8]` memories and one for the rest, stated at the entry | +24 to +26 / +9 to +10 |
| `d` | the same, with `requires` on every function | +121 to +128 / +53 to +57 |

`b1` and `b1q` are `b` and `bq` with the BIOS and the lookup tables left inside the core's state; that costs 1
to 2 instructions more in game.

**`e` is the one to use.** Its cost is that Blood has no safe way to turn a `[u8]` into a mutable reference to
a fixed array, so the host has to hand over the typed reference: a pointer argument of a `@c_fn` entry from C,
FFI from Blood.

Where the slices lose:

- A function with `requires` gets two hidden blame arguments from each caller and keeps its own check. The
  dispatch arms then differ from one another and are no longer merged: the ARM9 loop grew from 14 KB to 185 KB.
- A `mut [u8]` parameter reached the handlers as a pointer to the (pointer, length) pair, so each access
  loads the data pointer again and each constant sub-slice compares the length in memory.

## Execute hooks

```
add_hook(mut cpu, addr) -> bool      // up to 128 a CPU
remove_hook(mut cpu, addr)
run_slice(mut cpu, mut mem) -> Stop  // Stop.Slice, or Stop.Hook { pc, ran }
```

A stop comes before the instruction runs, once each time it is about to run. An instruction that was fetched
and then flushed by a jump does not stop. One whose condition fails stops with `ran` false. Calling
`run_slice` again resumes it, with the slice's remaining cycles as they were. The resume passes that one
instruction by its address and the count of instructions run, so a host that sets the PC back to the same
address while stopped does not get a second stop there.

While a CPU has no hook, `run_slice` runs the plain loops, which are unchanged. With a hook it runs copies of
them (`execute9h`, `execute7h`) that look up the next instruction's address in a map of 4096 halfword slots
before running it; a marked slot is settled by a search of the sorted list.

x86 instructions / least cycles, 5 interleaved rounds:

| | game 1 | game 2 | game 3 | boot |
|---|---|---|---|---|
| no hook support (`e`) | 105.2 / 46.2 | 104.3 / 44.4 | 107.3 / 47.4 | 124.2 / 42.7 |
| built with hooks, none set | 105.8 / 46.7 | 104.9 / 44.9 | 108.0 / 48.2 | 125.3 / 43.3 |
| 1 hook, never hit | 110.6 / 48.2 | 109.6 / 46.5 | 112.4 / 49.4 | 129.0 / 44.5 |
| 10 hooks, never hit | 110.7 / 48.3 | 109.7 / 46.5 | 112.5 / 49.4 | 129.4 / 44.7 |
| 100 hooks, never hit | 113.4 / 49.7 | 111.1 / 47.2 | 114.3 / 50.4 | 129.9 / 44.9 |
| 1 hook, hit | 112.6 / 48.9 | 110.7 / 46.9 | 112.9 / 49.6 | 129.3 / 44.6 |
| 10 hooks, hit | 113.2 / 49.1 | 111.7 / 47.1 | 114.7 / 50.2 | 130.0 / 44.9 |
| 100 hooks, hit | 116.2 / 51.3 | 115.8 / 49.6 | 116.9 / 52.2 | 131.1 / 45.5 |

- The hooks are in the busiest 4 KiB page of each case. "Hit" aims at 1 % of instructions stopping; the
  shares reached were 0.16 to 1.05 %, and most of the 100-hook sets had to reach outside that page.
- A stop costs roughly 200 to 500 x86 instructions and 80 to 260 cycles, with the harness's handler (it only
  counts) and the way back in.
- With none set, the extra 0.6 to 1.1 instructions are in the per-slice code around the loops (the typed stop
  and the `rederive` test): a build whose harness called the loops directly matched `e`'s instruction counts.
  It kept 0.3 to 0.5 extra cycles, for which I have no confirmed cause.

What checks them:

- 520 self-modifying programs (`../cpu-decoded/smc.py`) with 128 hooks on each CPU's code, resumed at every
  stop, every third one removed and set again: results identical to the reference build, and each CPU stops
  exactly as often as instructions ran at hooked addresses, counted separately (`make.py --oracle`).
- `hooktest.sh`: every stop of four recorded cases (address, opcode, registers, CPSR, `ran`, cycle count)
  compared with a trace from `tools/refcore`, without and with hooks added and removed at each stop.
- The recorded replays with hooks set, and with hooks changed at every stop, give unchanged results.

### Tried first and dropped

The first design ended the fetch window just before a hooked address, so that the slow fetch path made the
test and nothing else changed. It agreed with every recorded trace, but cost 9 to 12 instructions and 5 to 8
cycles with no hook set (the moved window tests, and changes of LLVM's inlining of the loop), and the count
above showed that it missed ARM9 hits in 404 of the 520 programs.

One thing from it is worth keeping for any change to the fetch window: UNPREDICTABLE ARM encodings write r15
without a jump (base writeback to r15, `LDRB r15`, `MUL` or `MRS` into r15), and the reference executes them.
So the window test has to remain a range test; r15 can move backwards without passing through a jump.

## rederive

`rederive(c9, c7, mem)` rebuilds the TCM windows and the translation cache, the bus times, the protection
runs and maps, the ARM7's code times, the fetch window and the hook maps. It leaves the shared WRAM mapping
and the ARM9's direct code memory and code time, which the original itself keeps from the last write or jump.
`--rederive N` calls it after about one slice in N.

The 127 recorded replays are identical with it at N = 100 and N = 30. **That is not evidence that no
invalidation is missing.** The replays change a mapping only in the first frames of the boot (2 changes of the
DTCM, 2 of the ITCM, 17 of the protection map, none of shared WRAM), and none of three planted missed
invalidations shows in any replay, with or without `rederive`:

| planted | tlbtest | wintest | 127 replays |
|---|---|---|---|
| no invalidation on a DTCM move | differs, 3 of 3 seeds | clean | all identical |
| no invalidation on a protection change | differs, 3 of 3 | clean | all identical |
| fetch window kept after ITCM moves | clean | stale, 3 of 3 | all identical |

`tlbtest` and `wintest` remain the guards. As a control, a derived value made wrong when the state is loaded
(`--plant load_time`) makes all 127 replays differ, and 126 of them match again with `--rederive 100`, so the
function does repair what it covers. The one left is the boot, which uses the wrong value in its first slice,
before any rebuild.

## Run all of it

```sh
./run.sh OUTDIR a b1 b1q b bq d dq e     # the layouts
./run.sh OUTDIR e eh                      # h after a tag: with hooks
```

Without any settings it builds, runs the self-modifying programs, `tlbtest`, `wintest` and `tools/blood-check`.
The rest needs recordings, named by environment variables:

| variable | what it gives |
|---|---|
| `VECTORS` | directory with `c2.bin` and `c4.bin` from `tools/cpufuzz` |
| `KIT` | directory with `exactp.sh BINARY JOBS` (the 127 replays) and `meas.sh BINARY REPS` (`bench` of the four cases) |
| `ROUNDS` | timing rounds, each building timed once a round; needs `KIT` |
| `CONTROL` | a binary timed beside them |
| `HOOKCASES` | a file, one case a line: `STATE LOG REF BIOS TRACE TRACEFRAMES BENCHFRAMES` (see `hooktest.sh`) |
| `PLANTS=1` | the planted invalidations and the control; needs `KIT` |

Run nothing else during timing rounds.
