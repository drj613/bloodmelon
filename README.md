# bloodmelon

A port of the [melonDS](https://github.com/melonDS-emu/melonDS) Nintendo DS emulator core to
[Blood](https://github.com/anomalyco/blood).

[bloodmelon](core/README.md#bloodmelon) runs a DS game from a melonDS savestate.
A request can press buttons, advance a set number of frames, stop on a condition and
return observations from both CPUs. The command line and the MCP server use the
same requests. A session waits between requests. Save a point to revisit it or
branch into another session.

The console renders both screens, mixes sound and captures display lines into
video memory. A run can write a [recording](core/recorder/README.md) for later
[queries](core/capture/README.md), or [what the 2D engines read](core/gpu_media/README.md) for
each line. See the [known limits](core/README.md#known-limits)
and the [comparison with melonDS](core/README.md#judged). There is no window yet.

| Path | What it is |
|---|---|
| [core](core/README.md) | The emulator core |
| [tools/refcore](tools/refcore/README.md) | The melonDS core as a headless program, the reference side |
| [tools/judge](tools/judge/README.md) | Runs two emulators side by side and finds the first difference |
| [tools/testroms](tools/testroms/README.md) | Runs hardware test ROMs and compares the results with melonDS |
| [tools/cpufuzz](tools/cpufuzz/README.md) | Single-instruction test vectors for both CPUs |
| [tools/spu-vectors](tools/spu-vectors/README.md) | Test vectors for the sound unit from the reference, and the checker for them |
| [tools/cart-vectors](tools/cart-vectors/README.md) | Test vectors for the cartridge slot from the reference, and the checker for them |
| [tools/io-vectors](tools/io-vectors/README.md) | Test vectors for the I/O registers, IPC, the divider and the keys from the reference, and the checker for them |
| [tools/vram-vectors](tools/vram-vectors/README.md) | Test vectors for the VRAM banks, their mappings and the renderers' views from the reference, and the checker for them |
| [tools/spi-rtc-vectors](tools/spi-rtc-vectors/README.md) | Test vectors for the SPI bus, the firmware and the clock chip from the reference, and the checker for them |
| [tools/wifi-vectors](tools/wifi-vectors/README.md) | Test vectors for the Wi-Fi unit from the reference, and the checker for them |
| [tools/linkcore](tools/linkcore/README.md) | Two linked consoles with repeatable results, the reference for linked play |
| [tools/blood-check](tools/blood-check/README.md) | Finds writes that Blood silently drops |
| [docs/port](docs/port) | How the melonDS core behaves, checked against its source |
| [docs/research](docs/research) | Hardware test results, and wireless in melonDS |
| [docs/blood-cheatsheet.md](docs/blood-cheatsheet.md) | Notes on Blood for emulator code |

Each tool's README says how to build and run it.

## Check a clean checkout

On Linux x86-64, use Blood 0.0.26, Python 3, bash, Git, CMake, GNU make, GCC with C++17
and zlib development headers. Give [refcore](tools/refcore/README.md) a separate clean Git checkout
of upstream melonDS at `94f9bf534cdd1e8f89232607241aef6ca9f23882`. The build applies its
instrumentation to a copy.

```sh
tools/check.sh --melonds /path/to/melonDS --test-roms /path/to/test-roms \
    --rom game.nds --save game.sav --states states --input keys.txt --frames 600
```

This builds both sides, checks for lost writes and runs the core, client and judge tests.
With clang and ld.lld on the path, it also builds six small [3D display tests](tools/testroms/reuse/README.md).
Two of them show a different picture when the emulator saves state every frame.
The results for both modes are in `reuse/summary.json`.

The command then checks the [hardware ROMs](tools/testroms/README.md). It runs the reference twice
on the first state and compares both emulators on every frame of every state. The second
comparison leaves out the per-frame save to check the ordinary rendering path too.

Use `--state FILE` for a single state or `--states DIR` for all `.mln` files in one
directory, including those with an extra `.gz` extension. Both options can repeat.
The save and [input file](tools/refcore/README.md) are optional. Without input, all
buttons stay released. For just the built-in tests, pass
`--melonds DIR` alone. Omitted suites are reported as skipped. A missing test ROM in a
requested suite, an unmatched frame or a failed check gives a nonzero exit status.

The command prints a new results directory under `TMPDIR`, defaulting to
`~/.cache/scratch/bloodmelon`. It holds the binaries, version and SHA-256 files,
`hardware.tsv` and the reference check `repeat.json` for the requested checks.
For each state in order, `with-state/1.json`, `with-state/2.json` and so on hold
the [judge](tools/judge/README.md) reports for all 17 groups. The matching files
under `without-state/` omit per-frame saves. Each report names its state. The ROM, save,
states and input script are listed with their hashes in `inputs.sha256`. The files
`melonds`, `source` and `source.sha256` identify the reference, the local revision and
changes, and the contents of `core` and `tools` before the build. A source archive
without a local Git revision is identified by its files.

An interrupted report keeps its `.part` suffix. A hardware or adapter failure still
lets the game comparisons run and gives the command a nonzero exit status. See
`status` for skipped suites and the final result. Keep these local paths private.

## Goals, in order

1. Match melonDS exactly: registers, memory, cycle counts, video and audio.
2. Speed.
3. Memory per instance.

The emulator is meant to be driven by scripts and AI agents first. Emulated time moves only when
told to, results are structured, and breakpoints, watchpoints and traces are part of the command
interface. A window for people comes later.

Linux x86-64 only for now. DSi mode is not planned.

## Games

No ROMs, BIOS files, saves or game data are included, and none are accepted. Use your own.

## Licence

GPL-3.0, the same as melonDS, whose code this is derived from. See [LICENSE](LICENSE).
This project is not affiliated with the melonDS team. Please do not send them bug reports about it.
