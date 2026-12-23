# bloodmelon

A port of the [melonDS](https://github.com/melonDS-emu/melonDS) Nintendo DS emulator core to
[Blood](https://github.com/anomalyco/blood).

**Status: nothing runs yet.** The current work is measuring melonDS and building the tool that will
compare the port with it, instruction by instruction.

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
