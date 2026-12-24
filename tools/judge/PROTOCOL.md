# Judge emulator protocol, version 1

The judge compares two emulator programs, side A and side B. Either side can be any
executable that implements this document. `tools/refcore` is the reference implementation.

Both sides must start the same way: see "Start state and determinism" in
[`../refcore/README.md`](../refcore/README.md).

A change to anything below is a new protocol version. Both sides and the judge move together.

## Invocation

```
PROGRAM <run|trace|dumpstate> --rom FILE [options]
```

| Option | Commands | Meaning |
|---|---|---|
| `--rom FILE` | all | Cart image. |
| `--save FILE` | all | Cart save to start from. Never written. |
| `--state FILE` | all | melonDS 14.0 savestate, plain or gzip. |
| `--input FILE` | all | Input script (`frame keymask [touch x y]`, keys active low). |
| `--frames N` | run, trace | Frames to run. |
| `--hash LIST` | run | Column groups, comma separated. |
| `--from A --to B --unit frame` | trace | Record frames `[A, B)`, 0 = first frame run. |
| `--events FILE` | trace | Write the event log of the window. |
| `--at N --dir DIR` | dumpstate | Run N frames, then write the dump into DIR. |

The judge appends the user's `--emu-arg` values, then `--a-arg`/`--b-arg`, after these.
`trace` writes its records to stdout.

Exit status 0 means success. `trace` exits 3 if the window was not finished. Any other
non-zero status is a failure. The judge treats early end of output, a stall, a timeout,
a non-zero exit and malformed output as failures, never as a match.

Output is ASCII. A program must not depend on anything else in the files the judge
writes to or reads from: before each `bisect` step the judge removes the event logs and
dump files of an earlier run.

## `run`

Text, one `\n`-terminated line at a time, **flushed after every frame**:

```
# judge-run v1
# firmware_sha256 <hex>
# start <space separated key=value pairs>
<header: tab separated column names>
<one line per frame: tab separated values>
```

`firmware_sha256` and `start` must be identical on both sides. After the last frame only a
`# final_state` line may follow.

Every requested column is present, in the order below, with a value on every line. A
missing column, an extra column, an empty value or `-` is an error.

Hashes are xxh64, seed 0, as 16 lowercase hex digits. Registers are 8 uppercase hex digits.
Counters are decimal.

| Group | Columns | Value |
|---|---|---|
| (always) | `frame` `nds_frame` `lag` `lines` | Harness frame number, `NumFrames`, lag flag, lines returned by the frame run. |
| (always) | `arm9_ts` `arm7_ts` `sys_ts` | Timestamps in cycles. ARM9 cycles are twice system cycles. |
| `cpu` | `arm9_r15` `arm9_cpsr` `arm9_regs` `arm9_bank`, same for `arm7` | Raw R15 and CPSR. `regs`: hash of R0-R15 then CPSR (17 words). `bank`: hash of `R_FIQ[8] R_SVC[3] R_ABT[3] R_IRQ[3] R_UND[3]`. |
| `mainram` | `mainram` | Main RAM, `MainRAMMask + 1` bytes. |
| `swram` `wram7` `itcm` `dtcm` | same names | Shared WRAM, ARM7 WRAM, physical TCMs. |
| `vram` | `vram` | Banks A to I in order. |
| `palette` `oam` | same names | Both engines. |
| `io` | `io` | The `u32` values listed by `dumpstate`'s `io.tsv`, in that order. |
| `fb` | `fb_top` `fb_bottom` | 256x192 BGRA after the frame. |
| `audio` | `audio_n` `audio` | Stereo sample count and hash of the resampled s16 output. |
| `audioraw` | `audioraw_n` `audioraw` | The same for the mixer's samples before resampling. |
| `state` | `state` | Hash of the whole melonDS savestate, with command FIFO padding bytes zeroed. |
| `unsaved` | `unsaved` | State savestates omit: DIV numerator, denominator, quotient, remainder and SQRT value (8 bytes each), SQRT result, key input, specular reciprocal table (4 x s32), then the current firmware image. |
| `events` | `events_n` `events` | Event count and hash of the frame's events, each as `u64 sys_ts, u32 kind, u32 a, b, c, d, u32 0` (32 bytes). |
| `insns` | `arm9_insns_n` `arm9_insns` `arm7_insns_n` `arm7_insns` | Instructions executed this frame per CPU and hash of their trace records (below). |

A hash column never holds the hash of no data (`ef46db3751d8e999`) unless its `_n` column
is 0, and no `_n` column is 0 in every frame of a comparison. A group a side cannot produce
is left out with `--columns`, not filled with a placeholder.

Columns appear in this group order: `cpu mainram swram wram7 itcm dtcm vram palette oam io
fb audio audioraw state unsaved events insns`.

The `state` column requires side B to produce byte-identical melonDS savestates, including
lazily updated timer and scheduler fields. A side that cannot yet must be compared with an
explicit `--columns` list; the judge's report names every group left out.

## `trace`

Binary, little-endian: the 8 bytes `RCTRACE1`, `u32` record size (96), `u32` 0, then one
record per instruction, both CPUs interleaved in execution order:

| Offset | Type | Field |
|---|---|---|
| 0 | u64 | instruction index of this CPU, counted from the start of the run |
| 8 | u64 | CPU timestamp before execution |
| 16 | u32 | address of the instruction |
| 20 | u32 | opcode (low 16 bits in Thumb) |
| 24 | u32[16] | R0-R15 before execution (R15 as the instruction sees it) |
| 88 | u32 | CPSR |
| 92 | u8 | CPU, 9 or 7 |
| 93 | u8 | 1 if Thumb |
| 94 | u16 | 0 |

An instruction whose condition fails is still recorded.

## Event log

Text. First line:

```
# arm9_insns	arm7_insns	sys_ts	kind	a	b	c	d
```

Then one line per event: the instruction counts of both CPUs when it happened, the system
timestamp, the kind and four 8-digit hex values. CPU numbers are 0 for ARM9, 1 for ARM7.

| kind | hash code | a | b | c | d |
|---|---|---|---|---|---|
| `irq_set` | 1 | cpu | IRQ number | | |
| `irq_taken` | 2 | cpu | R15 at entry | | |
| `dma_start` | 3 | cpu<<8 \| channel | source | destination | control |
| `scheduler` | 4 | event id | function id | parameter | |
| `io_write` | 5 | cpu<<8 \| width in bits | address | value | |

Event and function ids are melonDS's scheduler numbers.

## The three commands must agree

`judge bisect` reads `trace` and `dumpstate` only if they are the same execution as `run`.
Each side is checked against its own `run` record of the traced or dumped frame:

- each memory, framebuffer and audio dump, and `state.mln`, hashes to its column;
- per CPU, the number and the xxh64 of the trace records equal the `insns` columns;
- the number of event log lines and the hash of their 32-byte records equal the `events`
  columns.

Without the `insns` or `events` group only the parts that have a column are checked, and
an empty trace is still an error. `judge bisect` may trace two frames, the differing one
and the one before it.

## `dumpstate`

Writes these files into DIR, all required:

`mainram.bin swram.bin wram7.bin itcm.bin dtcm.bin vram_a.bin` to `vram_i.bin`,
`palette.bin oam.bin fb_top.bin fb_bottom.bin`,
`firmware.bin` (the firmware image the run started from),
`audio.bin audioraw.bin` (last frame's samples, interleaved s16 stereo),
`regs.txt` (`key value` lines), `io.tsv` (`name<TAB>hex` lines), `state.mln`.
