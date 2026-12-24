# bloodmelon

A port of the [melonDS](https://github.com/melonDS-emu/melonDS) Nintendo DS emulator core to
[Blood](https://github.com/anomalyco/blood).

**Status: there is no emulator here yet.** What exists:

- [docs/port](docs/port): how the melonDS core behaves, checked against its source, for writing the port
- [tools/judge](tools/judge): runs two emulators side by side and finds the first difference
- [tools/refcore](tools/refcore): the melonDS core as a headless program, the reference side
- [tools/testroms](tools/testroms): runs hardware test ROMs and compares the results with melonDS
- [docs/blood-cheatsheet.md](docs/blood-cheatsheet.md): notes on Blood for emulator code
- [prototypes](prototypes): small measured experiments for the interpreter, savestates, memory layout,
  linked play, capture and a window. None of them is the emulator

Next is a first scene running in lockstep with melonDS.

## Goals, in order

1. Match melonDS exactly: registers, memory, cycle counts, video and audio.
2. Speed.
3. Memory per instance.

It is built to be driven by AI agents and scripts first. Emulated time moves only when told to, results
are structured, and breakpoints, watchpoints and traces are part of the command interface. A window for
people comes later.

Linux x86-64 only for now. DSi mode is not planned.

## Games

No ROMs, BIOS files, saves or game data are included, and none will be accepted. Use your own.

## Licence

GPL-3.0, the same as melonDS, whose code this is derived from. See [LICENSE](LICENSE).
This project is not affiliated with the melonDS team. Please don't send them bug reports about it.
