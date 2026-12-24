# testroms

Runs NDS hardware test ROMs on an emulator and compares the results with those of reference melonDS. A melonDS port should produce the same list. The results and what they mean are in [docs/research/hardware-tests.md](../../docs/research/hardware-tests.md).

## Run

```sh
tools/testroms/run.sh --emu .work/refcore-build/refcore --roms DIR
```

`--emu` is any program with the [refcore](../refcore/README.md) command line. Only this form is used:

```
PROGRAM dumpstate --rom FILE --input SCRIPT --at FRAME --dir DIR
```

It must start the ROM with a direct boot, apply the input script, run `FRAME` frames and write VRAM bank A to `DIR/vram_a.bin`, then exit with status 0.

| Option | Meaning |
|---|---|
| `--roms DIR` | Directory searched, with its subdirectories, for the ROMs. They are identified by sha256, listed in `roms.tsv`. |
| `--out FILE` | Also write the results, tab-separated: ROM, screen, test, result. |
| `--jobs N` | Emulator processes at once (default 2). |
| `--keep DIR` | Keep the screen texts in `DIR` instead of a temporary directory. |

Needs bash, awk, sha256sum and a C++17 compiler.

| Exit status | Meaning |
|---|---|
| 0 | Every recorded entry ran and matched. |
| 1 | At least one result differs from `expected.tsv`, is missing, or is new. |
| 2 | The run could not start. |
| 3 | No differences, but a ROM was not found, so its entries are reported as `NOT RUN`. |

A recorded failure that still fails the same way is a match. A failing test that starts passing is a difference (`DIFFERS`), because the port is meant to match the reference.

## ROMs

No ROM is in this repository.

| ROM | Where to get it |
|---|---|
| `rockwrestler.nds` | committed in [RockPolish/rockwrestler](https://github.com/RockPolish/rockwrestler) at `b0067a06cddb` |
| `armwrestler.nds` | committed in [Atem2069/armwrestler-fixed](https://github.com/Atem2069/armwrestler-fixed) at `de92073daac1` |
| `gbe-{math,memory,dma,irq,thumb}.nds` | built from [shonumi/gbe-plus-nds-tests](https://github.com/shonumi/gbe-plus-nds-tests) at `a0df034a757a` with `build-gbe.sh` |

The first two repositories state no licence.

### Building the GBE+ ROMs

```sh
tools/testroms/build-gbe.sh path/to/gbe-plus-nds-tests DIR
```

Needs clang and ld.lld; devkitARM and ndstool are not used. The script differs from the upstream build in three ways:

- It removes the `#` from `ldr rX, =#value`, and rewrites the Thumb instructions that clang rejects in the THUMB ROM to the encodings GNU `as` picks.
- It adds a short ARM9 startup that moves DTCM and the stacks to `0x0B000000`, standing in for devkitARM's. Without it a direct boot leaves DTCM over shared WRAM, and Memory "ARM9 SHARED WRAM" fails with `FAIL 2` for that reason alone.
- It writes a minimal cartridge header.

So these are results for this build, not for the ROMs devkitARM would produce. The hashes in `roms.tsv` are from clang 22.1.8. Another version may produce different bytes, which are then reported as `NOT RUN`; to use them, check the results and update the hashes.

## How a result is read

Each screen in `screens.tsv` has an input script in `inputs/`. The runner dumps VRAM bank A and `screentext` turns it back into text.

- **rockwrestler** and **GBE+** are menu driven. The runner first checks that the menu cursor is on the named entry, and that the script does nothing after that but press and release A. Otherwise the result is `WRONG-MENU` or `BAD-INPUT`.
- **rockwrestler** tests give `OK`, `FAIL nnn` (subtest in hex) or `TIMEOUT nnn`, alone on the screen. Anything else is `NO-RESULT`.
- **armwrestler** and **GBE+** print one row per test. The page title is recorded too, and a test whose row has no verdict is `MISSING`.
- Screens that only print values (rockwrestler "initial state", GBE+ "BIOS RAM USAGE") are recorded as `VALUES` and a digest of the text. They are not counted as passes. The values depend on the boot method, BIOS and firmware.
- An emulator that crashes, runs for more than 120 s or writes no dump gives `ERROR`.

## Recorded results

`expected.tsv` was measured on melonDS `94f9bf534cdd1e8f89232607241aef6ca9f23882` through refcore: 142 tests pass, 3 fail, and 3 value screens. On the rockwrestler and armwrestler entries, the upstream build (twice) and a hooks build gave identical results. On the full list, the upstream and upstream hooks builds gave identical results.

To record again, run with `--out FILE`, check every changed line against the screen (`--keep DIR`), and replace the rows of `expected.tsv`, keeping its header.

## Not covered

- **arm7wrestler** is not built. It was written for GNU `as`. clang 22 reports 56 errors in `armwrestler-ds.s` (`tsts` and `cmns`, ARMv5 instructions that the test runs on the ARM7 on purpose, and writeback forms where the base is also the destination) and 301 in `thumbwrestler-ds.s` (pre-UAL Thumb syntax). Building it needs `arm-none-eabi-as` (devkitARM or binutils), which is not installed, or a hand conversion that could change what is tested.
- **GBE+ Timer** is not built: `source/common.s` defines `PRINT_VALUE`, `PARSE_VALUE` and `PRINT_VALUE_RET` twice.
- armwrestler's "THUMB LDM/STM" page contains no tests; only its title is compared.
