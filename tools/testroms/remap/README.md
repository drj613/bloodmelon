# Programs that change the memory map while they run

A CPU core that caches an address, a permission, a time or a fetched instruction is wrong
when the thing it was derived from changes and the cache is not dropped. A recorded run of
ordinary software rarely changes a mapping under running code, so it replays without error
on such a core. These DS programs do it on purpose.

`remap.py` builds each program for both CPUs with clang and ld.lld, records it on
[refcore](../../refcore/README.md) with the oracle log, replays the log on the core under
test and compares every hash and register column.

## Run

You need clang, ld.lld, Python 3, a refcore built with `-DREFCORE_HOOKS=ON`, and the
[CPU prototype](../../../prototypes/cpu-core/README.md) built with `--layout e --hooks`.

    ./remap.py --ref REFCORE --core CPU           # 7 everyday programs
    ./remap.py --ref REFCORE --core CPU --all     # every case and 40 generated programs

The exit status is 0 when every program agrees, or differs exactly as `known.tsv` says.
`--work DIR` keeps the ROMs, logs and reference output. No BIOS or game files are needed.

## Programs

`cases/` has one hand-written program for each subject.

| Case | What changes under running code |
|---|---|
| `dtcm` | DTCM moved and resized over data, code and the stack |
| `itcm` | ITCM resized and switched off, over main RAM and under the running code |
| `pu_data` | protection regions and permissions between accesses, with faults |
| `pu_exec` | execute permission around jumps, with prefetch aborts |
| `pu_cache` | cache and write buffer bits, unit on and off |
| `modes` | CPU mode switches around protected pages |
| `swram_arm9`, `swram_arm7` | shared WRAM banks while one CPU reads and runs from them |
| `gba_waits`, `gba_waits_arm7` | GBA slot wait states and ownership |
| `wifi_waits` | Wi-Fi power and wait states, code in Wi-Fi RAM |
| `code_cpu`, `code_dma`, `code_cross` | code written before it runs: by each CPU, by DMA, by the other CPU |
| `abort_load` | an aborted `LDR` (a known difference) |

`gen.py` writes a random program from a seed. Both CPUs call small routines, write over them
and move the memory map, and report every value. `gen-7` is the program of seed 7.

`common.h` has the start-up code, the exception handlers and the macros. A program reports a
value by storing it to the palette (ARM9) or to unmapped VRAM (ARM7), which the oracle log
carries and the replay compares.

## What catches a missed invalidation

`plants.py` leaves out one invalidation at a time in a copy of the prototype, rebuilds it and
runs every program. It fails unless the unchanged build passes all of them and every plant is
caught. It builds the prototype once for each plant.

    ./make.py /tmp/e --layout e --hooks                     # in prototypes/cpu-core
    ./plants.py --ref REFCORE --proto /tmp/e --work /tmp/plants

The prototype keeps no decoded code, so the three `code-` plants use a stand-in: a second
copy of the memories code runs from, which fetches read and every writer must update. The
`stand-in` build, where all writers do, passes every program.

| Plant | What is left out | Everyday programs that catch it | All programs that do, of 55 |
|---|---|---|---|
| `dtcm-flush` | translation cache flush on a DTCM change | `dtcm` | 2 |
| `itcm-flush` | translation cache flush on an ITCM change | `itcm` | 1 |
| `wram-flush` | translation cache flush on a shared WRAM switch | `gen-18` | 5 |
| `protection-flush` | translation cache flush on a protection change | `modes`, `pu_exec` | 17 |
| `jump-check` | forgetting which page a jump was last allowed into | `pu_exec` | 1 |
| `mode-tlb-key` | the translation cache key on a mode change | `modes` | 1 |
| `mode-protection-map` | the protection map on a mode change | `modes`, `gen-18` | 21 |
| `itcm-window` | fetch window after an ITCM size write | `itcm` | 1 |
| `control-window` | fetch window after a control register write | `itcm` | 1 |
| `control-cache-bits` | repaint when a cache enable bit changes | `gen-15`, `gen-18` | 34 |
| `data-cacheable` | repaint on a data cacheability write | `gen-15` | 19 |
| `code-cacheable` | repaint on a code cacheability write | `gen-15` | 14 |
| `data-permission` | repaint on a data permission write | `modes`, `gen-15` | 20 |
| `code-permission` | repaint on a code permission write | `pu_exec`, `gen-15` | 18 |
| `region` | repaint on a region register write | `gen-15`, `gen-18` | 31 |
| `arm7-code-times` | ARM7 code times after its bus times change | `wifi_waits` | 1 |
| `slot-waits` | retiming on an `EXMEMCNT` change | `gen-15`, `gen-18` | 39 |
| `wifi-waits` | retiming on a `WIFIWAITCNT` change | `wifi_waits`, `gen-15` | 39 |
| `wifi-power` | retiming on a Wi-Fi power change | `wifi_waits`, `gen-15`, `gen-18` | 41 |
| `code-arm9` | stand-in: ARM9 stores do not update the code copy | `itcm`, `modes`, `pu_exec`, `gen-15`, `gen-18` | 51 |
| `code-arm7` | stand-in: ARM7 stores do not | `gen-15`, `gen-18` | 44 |
| `code-dma` | stand-in: DMA writes do not | `gen-15`, `gen-18` | 42 |

The seven everyday programs are the fewest that catch all 22. `plants.py` fails when they
miss one.

## Differences from the reference

`known.tsv` lists the programs that differ on the unchanged prototype, with the first line
the replay prints.

- `abort_load`: when the protection unit refuses an `LDR`, melonDS writes an uninitialised
  local variable to the destination register (`A_LDR` and the other single loads and `SWP`
  in `ARMInterpreter_LoadStore.cpp`). The prototype leaves the register alone. The other
  programs load with `LDM` wherever a load may abort.
- `gba_waits_arm7`: the ARM7 owns the GBA slot and writes its own wait states. melonDS
  retimes the slot. The prototype's replay retimes only when the ARM9's copy changes.

The prototype's `--rederive` rebuilds the protection maps from all eight regions. melonDS
repaints only one region when a permission or cache register changes, even under a higher
one, and the plain replay does the same. So `--rederive` reports a difference on programs
that write such a register while regions overlap (`pu_data` and many generated ones).

## Limits

- The oracle log has no record of a DMA write to an I/O register, so no program does one.
- VRAM, OAM, palette, I/O, cartridge and Wi-Fi RAM reads are answered by the log. A wrong
  VRAM bank mapping does not show here.
- Not covered: DSi hardware, high exception vectors, BIOS protection, timer and IRQ delivery
  during a remap, and the main RAM timing bits of `EXMEMCNT`.
