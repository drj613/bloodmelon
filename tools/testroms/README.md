# testroms

Runs NDS hardware test ROMs on an emulator and compares the results with those of melonDS. A
melonDS port should produce the same list.

[remap](remap/README.md) is a separate test: programs that change the memory map while they run.
[mainloop](mainloop/README.md) does the same for interrupts, timing registers and sleep mode.
[vram](vram/README.md) does the same for video memory.
[capture](capture/README.md) does the same for display capture.

## Run

```sh
tools/testroms/run.sh --emu .work/refcore-build/refcore --roms DIR
```

| Option | Meaning |
|---|---|
| `--emu PROGRAM` | The emulator. See below. |
| `--roms DIR` | Searched, with its subdirectories, for the ROMs. They are identified by the sha256 in `roms.tsv`. |
| `--bios DIR` | Passed on to an emulator that has no BIOS images of its own. |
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

A recorded failure that fails the same way is a match. A recorded failure that now passes is a
difference (`DIFFERS`), because a port has to match melonDS.

`PROGRAM` is anything with the [refcore](../refcore/README.md) command line. Only this form is
used, with `--bios` when it was given:

```
PROGRAM dumpstate --rom FILE [--bios DIR] --input SCRIPT --at FRAME --dir DIR
```

It must start the ROM with a direct boot, apply the input script, run `FRAME` frames, write VRAM
bank A to `DIR/vram_a.bin` and exit with status 0.

The [Blood console](../../core/README.md) reads its BIOS images from files. `freebios.sh` writes
the ones built into melonDS:

```sh
tools/testroms/freebios.sh path/to/melonDS BIOSDIR
tools/testroms/run.sh --emu core/nds/nds --bios BIOSDIR --roms DIR
```

## ROMs

No ROM is in this repository. The first three repositories below state no licence.

| ROM | Where to get it |
|---|---|
| `rockwrestler.nds` | committed in [RockPolish/rockwrestler](https://github.com/RockPolish/rockwrestler) at `b0067a06cddb` |
| `armwrestler.nds` | committed in [Atem2069/armwrestler-fixed](https://github.com/Atem2069/armwrestler-fixed) at `de92073daac1` |
| `arm7wrestler.nds` | built from [Arisotura/arm7wrestler](https://github.com/Arisotura/arm7wrestler) at `05137604887e` with `build-arm7wrestler.sh` |
| `gbe-{math,memory,dma,irq,thumb}.nds` | built from [shonumi/gbe-plus-nds-tests](https://github.com/shonumi/gbe-plus-nds-tests) at `a0df034a757a` with `build-gbe.sh` |

### Build arm7wrestler

```sh
tools/testroms/build-arm7wrestler.sh path/to/arm7wrestler DIR
```

Needs the GNU binutils for `arm-none-eabi`, not devkitARM or ndstool. The sources are used as they
are. In place of devkitARM's startup code, a few instructions set the stacks of both CPUs and
the ARM9's VBlank interrupt handler. The hash in `roms.tsv` is from binutils 2.45.

### Build the GBE+ ROMs

```sh
tools/testroms/build-gbe.sh path/to/gbe-plus-nds-tests DIR
```

Needs clang and ld.lld, not devkitARM or ndstool. The script differs from the upstream build in
three ways:

- It removes the `#` from `ldr rX, =#value`, and rewrites the Thumb instructions that clang
  rejects in the THUMB ROM to the encodings GNU `as` picks.
- It adds a short ARM9 startup, in place of devkitARM's, that moves DTCM and the stacks to
  `0x0B000000`. Without it a direct boot leaves DTCM over shared WRAM, and Memory
  "ARM9 SHARED WRAM" fails with `FAIL 2`.
- It writes a minimal cartridge header.

The results hold for this build, not for devkitARM's. The hashes in `roms.tsv` are from clang
22.1.8. A ROM with other bytes is reported as `NOT RUN`; check its results and update the hash.

## How a result is read

Each screen in `screens.tsv` has an input script in `inputs/`. The runner dumps VRAM bank A and
`screentext` turns it back into text.

- rockwrestler and GBE+ are menu driven. The runner checks that the menu cursor is on the named
  entry and that the script only presses and releases A after that. Otherwise the result is
  `WRONG-MENU` or `BAD-INPUT`.
- A rockwrestler test gives `OK`, `FAIL nnn` (subtest in hex) or `TIMEOUT nnn`, alone on the
  screen. Anything else is `NO-RESULT`.
- armwrestler, arm7wrestler and GBE+ print one row per test. The page title is recorded too, and
  a test whose row has no verdict is `MISSING`.
- Screens that only print values (rockwrestler "initial state", GBE+ "BIOS RAM USAGE") are
  recorded as `VALUES` and a digest of the text, and do not count as passes. The values depend on
  the boot method, BIOS and firmware.
- An emulator that crashes, runs for more than 120 s or writes no dump gives `ERROR`.

## Recorded results

`expected.tsv` holds the results of melonDS `94f9bf534cdd1e8f89232607241aef6ca9f23882` through
refcore: 221 tests pass, 3 fail and 3 screens print values. Upstream and hooks builds of refcore
give identical results. [hardware-tests.md](../../docs/research/hardware-tests.md) explains the
failures.

To record again, run with `--out FILE`, check every changed line against the screen
(`--keep DIR`), and replace the rows of `expected.tsv`, keeping its header.

## Not covered

- arm7wrestler's "ARM V5TE TESTS" page: only its title is compared. Its eight tests need a BIOS
  that hands an undefined instruction to the program. FreeBIOS does not, so the ARM7 stops at the
  first one.
- arm7wrestler's Thumb `LDMIA` and `STMIA` always print `OK`: the program compares the values but
  records no failure.
- GBE+ Timer is not built: `source/common.s` defines `PRINT_VALUE`, `PARSE_VALUE` and
  `PRINT_VALUE_RET` twice. No other ROM here uses a timer prescaler.
- armwrestler's "THUMB LDM/STM" page has no tests. Only its title is compared.
