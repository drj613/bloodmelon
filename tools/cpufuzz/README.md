# cpufuzz: single-instruction test vectors

Test tooling for the CPU interpreter. It runs one instruction at a time on the unchanged melonDS
interpreter and records the machine before and after, for both CPUs, ARM and Thumb. The vectors
are not stored in the repository; a seed regenerates them.

- [FORMAT.md](FORMAT.md): the file layout.
- [DIFFERENCES.md](DIFFERENCES.md): where the reference disagrees with the manuals.
- [examples/read.blood](examples/read.blood): reads a vector file from Blood.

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

The default set is 142,355 vectors in 100 MB; scale 4 is 300,110 vectors in 211 MB. The same seed
gives the same bytes. `check` runs the file backwards, so unrecorded state cannot carry over as
it did when the file was made. `--forward` runs it in file order.

## What is in a set

- 64 x scale random vectors per handler and CPU, half of the register values from a list of edge
  values.
- One vector for each of the 4,096 ARM and 1,024 Thumb dispatch table entries on both CPUs,
  because handler coverage alone misses a decoder that picks the wrong handler. The reference
  table has one [wrong entry](DIFFERENCES.md).
- Directed vectors for condition codes, shift amounts, R13 and R15 in every register field of
  every handler, block transfers, alignment and memory boundaries, mode changes, CP15 and
  exceptions.
- Five machine configurations of protection unit, caches and TCMs, which between them use all
  four shared-WRAM mappings.

Every expected value comes from the reference. The generator only chooses operands. It drops a
load or store that would hit a device range (11 of 142,366 requests in the default set, all with
R15 as destination).

## Limits

- No vector touches `04000000-0AFFFFFF` (device registers, palette, video memory, OAM,
  cartridge): what happens there is device behaviour, not the CPU's.
- No interrupts.
- Exactly one instruction runs per vector.

## Coverage

`cpufuzz coverage` counts inside the reference. All 349 ARM handlers (including `A_BLX_IMM`) run
on the ARM9 and 348 on the ARM7, whose `Execute()` never calls `A_BLX_IMM`. All 62 Thumb handlers
run on both. Each handler runs at least 65 times. Vectors whose condition fails, or with
condition 15 on the ARM7, record no handler.

## Planted errors

`plant` changes one thing in about a thousand vectors at a time (a result, a flag, a memory
access, a cycle count, an input, the header and so on) and runs the same check as `check`. All
are detected. One kind of change cannot be, because it leaves the vector true: an input that the
instruction overwrites without reading.

## Compiler-dependent results

The reference is built with `-fwrapv`. These lines in melonDS `src/` at `94f9bf5` have results
that C++ does not fix. Each such vector has a bit set in `ub_mask`;
[FORMAT.md](FORMAT.md#ub_mask) says what the reference build does.

| Where | What | Vectors (`ub_mask` bit) |
|---|---|---:|
| `ARMInterpreter_ALU.cpp` 149 | `1 << (s-1)` with `s - 1` of 32 or more: `ROR` by register. The other carry shifts are guarded | 1,027 (1) |
| `ARMInterpreter_ALU.cpp` 86, 92, 101, 138, 141, 145, 149 | `1 << 31` on a signed int | 1,654 (2) |
| `ARMInterpreter_ALU.cpp` 922, 1040 | signed 64-bit `+=` in `SMLAL`, `SMLALxy` (defined by `-fwrapv`) | 66 (4) |
| `CP15.cpp` 114, 138 | `0x200 << n`, `n` up to 31 | 83 (8) |
| `ARMInterpreter_LoadStore.cpp` 97, 114, 130, 139, 366, 566, 631, 741 | value used after a read that aborted and wrote nothing | 288 (16) |

Where an aborted load would put its leftover value in R15, there is no vector. Right shift of a
negative signed value (every `ASR`) is also implementation-defined before C++20. It is not marked;
GCC shifts arithmetically.

### Comparing with another build

The vectors apply to another melonDS binary only if it compiles the CPU the same way:

```sh
python3 -I tools/cpufuzz/scripts/samecode.py BUILD/cpufuzz /path/to/other/melonDS
```

It finds each CPU function of this build in the other binary's code, ignoring only addresses, and
checks that direct calls go to the matching functions. Every function it reports as found runs the
same instructions. Read the disassembly of any it does not find.
