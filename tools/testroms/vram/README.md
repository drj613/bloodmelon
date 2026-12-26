# Programs for video memory

A recorded run of ordinary software takes few of the ways into video memory. These DS
programs read and write VRAM, palette and OAM with both CPUs and their DMA channels, run
code from VRAM and let display capture write it. Capture has
[programs of its own](../capture/README.md).

## Run

The programs use the runner of the [remap programs](../remap/README.md), which needs clang,
ld.lld, Python 3, a refcore built with `-DREFCORE_HOOKS=ON`, and a build of
[core/nds](../../../core/README.md).

    ../remap/remap.py --ref REFCORE --core NDS --suite .

The exit status is 0 when every column of every program agrees with the reference. The replay
compares every value a program reads and, after each frame, hashes of VRAM, palette and OAM.

## Programs

| Case | What it does |
|---|---|
| `access` | palette, OAM, VRAM and the bank registers in every width, by both CPUs and their DMA channels, with each engine off and with two banks in one place |
| `code` | both CPUs run code from VRAM and write over it |
| `capture` | display capture writes lines that the ARM9 and a DMA channel read |
| `capture_vcount` | a VCOUNT write moves a frame that captures, which skips lines of the picture |
