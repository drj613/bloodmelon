# cpufuzz: single-instruction test vectors

Test tooling for the CPU interpreter. It runs one instruction at a time on the unchanged
melonDS interpreter and records the machine before and after, for both CPUs, ARM and
Thumb. The vectors are not stored in the repository: they are regenerated from a seed.

- `FORMAT.md`: the file layout.
- `DIFFERENCES.md`: where the reference disagrees with the manuals.
- `examples/read.blood`: reads a vector file from Blood.

GPL-3.0-or-later (it links melonDS).

## Build and run

```sh
cmake -S tools/cpufuzz -B BUILD -DMELONDS_SRC=/path/to/melonDS   # upstream 94f9bf5
cmake --build BUILD -j2 --target cpufuzz

BUILD/cpufuzz gen vectors.bin                  # seed 1, scale 1
BUILD/cpufuzz gen big.bin --seed 7 --scale 4   # more random vectors
BUILD/cpufuzz check vectors.bin                # rerun all on the reference; exit 0 if all match
BUILD/cpufuzz plant vectors.bin                # plant errors; exit 0 if all are detected
BUILD/cpufuzz coverage vectors.bin             # dispatches per handler and CPU
BUILD/cpufuzz summary vectors.bin
BUILD/cpufuzz show vectors.bin 1234
BUILD/cpufuzz totals vectors.bin               # same line examples/read.blood prints
BUILD/cpufuzz timings                          # bus timing tables behind the cycle counts
```

The default set is 142,355 vectors in 100 MB. Scale 4 is 300,110 vectors in 211 MB. On a
busy 4-core laptop at low priority, `gen` takes about 20 s and `check` about 20 s for the
default set, 26 s for scale 4. The same seed gives the same bytes.

`check` runs the file backwards, so state the file fails to record cannot carry over
from one vector to the next the way it did when the file was made. `--forward` runs it in
file order.

## What is in a set

- Random vectors: 64 x scale per handler and CPU, with register values half from a list
  of edge values.
- One vector for each of the 4,096 ARM and 1,024 Thumb dispatch table entries, on both CPUs.
  The reference table has a wrong entry (see `DIFFERENCES.md`), and handler coverage alone
  does not show a decoder that picks the wrong handler for some encodings.
- Directed vectors: all 16 condition codes against all flag values; every shift kind with
  amounts 0, 1, 2, 30, 31, 32, 33, 255, 256 and more; R13 and R15 in every register field
  of every handler; block transfers with every P/U/S/W/L combination and lists that are
  empty, hold only the base, or hold it first, middle or last; every load and store at
  each alignment and in each memory, and multi-word ones across the boundaries between
  memories; loads and jumps into R15 with and
  without Thumb; saturation; multiplies; every `MSR` field mask from every mode; exception
  returns between all modes; CP15 reads and writes; SWI, undefined, BKPT; data and
  prefetch aborts.
- Five machine configurations: protection unit, caches and TCMs on; all off; protection
  with holes; TCMs with the protection unit off and a DTCM over main RAM; protection
  without caches. Between them they use all four shared-WRAM mappings.

No vector touches `04000000-0AFFFFFF` (device registers, palette, video memory, OAM,
cartridge): what happens there is device behaviour, not the CPU's. No interrupts. Exactly
one instruction runs per vector.

The expected values all come from the reference. The generator only chooses operands. For
loads and stores it predicts the address first, and drops the request if that lands in a
device range (11 of 142,366 requests in the default set, all with R15 as destination).

## Coverage

Counted inside the reference: the entries of its two dispatch tables are replaced with
counting stubs, and `A_BLX_IMM`, called directly by `Execute()`, is wrapped by the linker.

| | handlers | run on ARM9 | run on ARM7 | fewest runs of one handler |
|---|---:|---:|---:|---:|
| ARM (and `A_BLX_IMM`) | 349 | 349 | 348 | 81 |
| Thumb | 62 | 62 | 62 | 65 |

Not reachable: `A_BLX_IMM` on the ARM7, whose `Execute()` never calls it. Opcodes with
condition 15 do nothing there; vectors for that exist and record no handler.

A vector whose condition fails dispatches nothing (6,495 in the default set).

## Planted errors

`plant` changes one thing in about a thousand vectors at a time and runs the same check
as `check`. All are detected: result register, next PC, flags, mode, Thumb bit, banked
register, SPSR, FIQ bank, memory value, memory address, missing write, extra write,
fetched words, cycle count, data access timing, code fetch timing, data region, halted,
exception bits, handler index, CP15 register, `ignore_mask`, `ub_mask`, input register,
input memory, input fetched words, input opcode, input fetch timing; and a truncated
file, a changed magic, handler name or profile.

One kind of change cannot be detected, because it leaves the vector true: an input the
instruction overwrites without reading. The input-register plant therefore only changes a
register that survives the instruction.

## Compiler-dependent results

The reference is built with `-fwrapv`. Lines in `src/` of melonDS at `94f9bf5`:

| Where | What | Vectors (`ub_mask` bit) |
|---|---|---:|
| `ARMInterpreter_ALU.cpp` 149 | `1 << (s-1)` with `s - 1` of 32 or more: `ROR` by register. The other carry shifts are guarded | 1,027 (1) |
| `ARMInterpreter_ALU.cpp` 86, 92, 101, 138, 141, 145, 149 | `1 << 31` on a signed int | 1,654 (2) |
| `ARMInterpreter_ALU.cpp` 922, 1040 | signed 64-bit `+=` in `SMLAL`, `SMLALxy` (defined by `-fwrapv`) | 66 (4) |
| `CP15.cpp` 114, 138 | `0x200 << n`, `n` up to 31 | 83 (8) |
| `ARMInterpreter_LoadStore.cpp` 97, 114, 130, 139, 366, 566, 631, 741 | value used after a read that aborted and wrote nothing | 288 (16) |

Also implementation-defined before C++20, and unmarked: right shift of a negative signed
value (every `ASR`), which GCC does arithmetically.

What the reference build does was checked against the vectors: ROR by more than 32 takes
bit `(s - 1) mod 32` (as hardware does), long accumulates wrap, a TCM size field of 23 or
more gives a 4 KiB DTCM or a zero-sized ITCM. An aborted load leaves stack garbage in the
register; such registers are in `ignore_mask`. If the garbage would go to R15 there is
no vector.

### Comparing with another build

Vectors are only good for another melonDS binary if it compiles the CPU the same way:

```sh
python3 -I tools/cpufuzz/scripts/samecode.py BUILD/cpufuzz /path/to/other/melonDS
```

It finds each CPU function of this build in the other binary's code, ignoring only
addresses, and checks that direct calls go to the matching functions. Every function it
reports as found runs the same instructions. Read the disassembly of any it does not
find.
