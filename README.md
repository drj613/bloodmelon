# bloodmelon

A port of the [melonDS](https://github.com/melonDS-emu/melonDS) Nintendo DS emulator core to
[Blood](https://github.com/anomalyco/blood).

It runs a game without pictures. The CPUs, the main loop, the I/O registers, video memory, the
sound unit, the cartridge slots, the SPI bus with its firmware and touch screen, the clock chip,
the Wi-Fi unit and the 3D geometry engine are connected and match melonDS on recorded input. Both
renderers are written and match it too, but are not connected yet. A console starts from a melonDS
savestate or straight from a ROM. The `bloodmelon` program runs a savestate and answers in JSON
with the values, lists, breakpoint hits and writes it was asked for. Only a game that uses display
capture still needs a recording of the same run from the reference. Runs can be recorded in a
compact capture format and searched. Next is connecting the renderers.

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
