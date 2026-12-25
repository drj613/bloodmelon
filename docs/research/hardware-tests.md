# Hardware test ROMs and hardware behaviour

melonDS passes 142 of these tests and fails 3. A port has to give the same results from the same
start.

[hardware-tests.json](hardware-tests.json) has one record per test, 242 in all: `rom`, `test`,
`checks`, `expected-source`, `citation`, `readout`, `measured`, and sometimes `note` or
`evidence`. Only 22 (all rockwrestler) have any statement that the expected values were checked
on hardware, and it covers that ROM as a whole, not single values. The other 220 are `unknown`.

"The reference" is upstream melonDS at commit
[`94f9bf534cdd`](https://github.com/melonDS-emu/melonDS/tree/94f9bf534cdd1e8f89232607241aef6ca9f23882)
(2026-04-10); `src/...` paths are in it. Pass and fail results are measured by running the ROMs on
it with [tools/testroms](../../tools/testroms/README.md). The sections on hardware behaviour come
from reading documentation and source.

## Measured results

The reference runs through `tools/refcore` with a direct boot, FreeBIOS, generated firmware, the
software renderer and the RTC at 2000-01-01 00:00:00.

| ROM | Records | Pass | Fail | Values only | Not run |
|---|---|---|---|---|---|
| rockwrestler | 25 | 20 | 3 | 2 | 0 |
| armwrestler-fixed (ARM9) | 77 | 77 | 0 | 0 | 0 |
| arm7wrestler (ARM7) | 87 | 0 | 0 | 0 | 87 |
| GBE+ Math | 9 | 9 | 0 | 0 | 0 |
| GBE+ Memory | 12 | 11 | 0 | 1 | 0 |
| GBE+ DMA | 8 | 8 | 0 | 0 | 0 |
| GBE+ IRQ | 11 | 11 | 0 | 0 | 0 |
| GBE+ THUMB | 6 | 6 | 0 | 0 | 0 |
| GBE+ Timer | 7 | 0 | 0 | 0 | 7 |
| Total | 242 | 142 | 3 | 3 | 94 |

The `readout` field says how to read each result, with PC addresses for an emulator that has
hooks. The GBE+ ROMs are built with clang. [tools/testroms](../../tools/testroms/README.md#not-covered)
says why two ROMs are not run.

### The three failures

All are in rockwrestler. A failing subtest stops its test, so the later subtests of these three
give no result on the reference.

| Subtest | What the reference does | Why |
|---|---|---|
| LDM / STM `0x00B` | `ldmia r2!, {}` leaves `r2` at `0x02007964`. The test expects `r2 + 0x40`, `0x020079A4`. | `A_LDM` adds nothing to the base when the register list is empty (`src/ARMInterpreter_LoadStore.cpp:393-468`). |
| TCM `0x010` | With DTCM load mode on, a read at the DTCM address returns DTCM (`0x12345678`). The test expects the shared WRAM underneath (`0x1A2B3C4D`). | `UpdateDTCMSetting` looks at CP15 control bit 16 (enable) and never at bit 17 (load mode) (`src/CP15.cpp:106-132`). |
| IPCFIFO `0x025` | A read from the drained FIFO returns the first of the last 16 words (`0x11000000`). The test expects the last word read (`0x1100000F`). | The empty-FIFO read path uses `Peek()`, which returns the slot at the read pointer (`src/NDS.cpp:3103-3107`, `src/FIFO.h:79-82`). The test's source comment says it "seems to fail on desmume/melonDS". |

## Sources and licences

[tools/testroms](../../tools/testroms/README.md#roms) lists where to get the ROMs it runs. The
others are [arm7wrestler](https://github.com/Arisotura/arm7wrestler) `05137604887e` (needs
devkitARM) and the original [armwrestler](https://github.com/mic-/armwrestler) `9702182be3d3`
(its font file is missing; armwrestler-fixed changes only its startup file).

Only the GBE+ tests state a licence (GPL-2.0-or-later) and can be redistributed. Fetch the others
at test time and keep them out of the repository.

## Where the expected values come from

- rockwrestler: the README thanks a contributor "for helping me test on hardware". There is no
  per-test record. The math tests check results, not timing. The LDM/STM set was contributed
  separately, and subtest 0x16 expected a wrong value until commit
  [37cf226f](https://github.com/RockPolish/rockwrestler/commit/37cf226f), so it is `unknown`.
- armwrestler and arm7wrestler: no statement.
- GBE+: no statement. It was written to find faults in the GBE+ emulator. `THUMB_TEST_1_6` compares
  flags with a value that can never match, and `THUMB_TEST_1_5` accepts either of two flags.

## Behaviour where emulators commonly differ

Sources: [GBATEK](https://problemkaputt.de/gbatek.htm);
[ARM9E-S TRM, DDI 0165B](https://documentation-service.arm.com/static/5e8e2f18fd977155116a77fb)
(the core inside ARM946E-S);
[ARM946E-S TRM, DDI 0201D](https://documentation-service.arm.com/static/5e8e3ee588295d1e18d3aa82);
[ARM7TDMI TRM, DDI 0029G](https://documentation-service.arm.com/static/5e8e1323fd977155116a3129);
[ARM ARM, DDI 0100I](https://documentation-service.arm.com/static/5f8dacc8f86e16515cdb865a).
"Differs:" marks where the reference does not follow the documentation. melonDS itself notes few
of them.

### Instruction timing

| Point | Documentation | Reference |
|---|---|---|
| ARM9 load-use and multiply-result interlocks | 1 cycle after a word load, 2 after a byte, halfword or unaligned load; 1 after a multiply used at once (DDI 0165B ch. 8) | Differs: none modelled (`src/ARMInterpreter_ALU.cpp:967` and following, "TODO: interlock??") |
| ARM9 `MUL`/`MULS` | 2 and 4 cycles | Same (`src/ARMInterpreter_ALU.cpp:777-788`) |
| ARM9 long multiplies | 3 cycles, 5 with S | Differs: 2 and 4 with single-cycle code fetch (`src/ARMInterpreter_ALU.cpp:837-848`) |
| ARM9 `MRS`, `MSR` | `MRS` 2; `MSR` 1 for flags only, else 3 | Differs: 1 (`src/ARMInterpreter.cpp:124,177,205`) |
| ARM7 multiply | m = 1..4 by how many top bytes of Rs are all zeros or all ones (unsigned long forms: zeros only); long +1, accumulate +1 | ARM encodings match. Differs: Thumb `MUL` tests only for zero bytes, so small negative operands cost 4 (`src/ARMInterpreter_ALU.cpp:1468-1474`) |
| Coprocessor and exception entry | | "checkme" on two (`src/ARMInterpreter.cpp:234,262`); "CHECK LDRD/STRD TIMINGS" (`src/ARMInterpreter_LoadStore.cpp:238`) |

### Flags

| Point | Documentation | Reference |
|---|---|---|
| C after `MULS` | ARMv5: unchanged. ARMv4: unpredictable (ARM ARM), "destroyed" (GBATEK) | ARM9 unchanged, ARM7 cleared (`src/ARMInterpreter_ALU.cpp:774,834,1470`). The ARM7 choice has no hardware citation |
| Q after `QDADD`/`QDSUB` doubling saturates | set | set, marked CHECKME (`src/ARMInterpreter_ALU.cpp:1120,1146`) |

### Bus, TCM and cache

| Point | Documentation | Reference |
|---|---|---|
| Caches | 8 KB instruction, 4 KB data, 4-way, 32-byte lines, pseudo-random or round-robin replacement (CP15 bit 14); 16-entry write buffer | Differs: no cache contents; cacheable regions cost a fixed 3 cycles as "an average between cache hits and cache misses" (`src/CP15.cpp:33-39`) |
| ITCM data read during ITCM fetch | one stall (DDI 0201D §5.5.3) | marked: `src/ARM.h:283,295` |
| ARM9 nonsequential penalty, 32-bit access on 16-bit buses | GBATEK "DS Memory Timings": +3 on nonsequential, except TCM, cache and (for data) main RAM rules it lists | table-driven with several TODOs (`src/NDS.cpp:245-255,256-275`); ARM7 main RAM write parallelism capped with a TODO (`src/ARM.cpp:1230`) |
| CPU during DMA | keeps running from TCM or cache | Differs: stopped (`src/DMA.cpp:190`, TODO) |
| `EXMEMCNT` power-on value | | guessed: "TODO figure out what they should be" (`src/NDS.cpp:479-482`) |

### Unaligned access

| Point | GBATEK | Reference |
|---|---|---|
| `LDR`, `SWP` | aligned read rotated right by 8×(addr&3); `SWP` writes unrotated | Same (`src/ARMInterpreter_LoadStore.cpp:98,115,368`) |
| `STR`, `STRH`, `LDM`, `STM` | low bits ignored | Same |
| ARM9 `LDRH`/`LDRSH` odd address | forced aligned | Same |
| ARM7 `LDRH` odd address | aligned halfword rotated right by 8 | Differs: forced aligned (`src/ARM.cpp:1131`) |
| ARM7 `LDRSH` odd address | behaves as `LDRSB` | Differs: sign-extended aligned halfword (`src/ARMInterpreter_LoadStore.cpp:310-317`) |

No test for the two ARM7 rows was found in these ROMs.

### LDM/STM with the base in the list, and empty lists

The ARM ARM calls most of these UNPREDICTABLE. GBATEK gives observed rules.

| Point | GBATEK | Reference |
|---|---|---|
| `LDM` writeback, ARM9 | written back if the base is the only register or not the last | Same (`src/ARMInterpreter_LoadStore.cpp:444-459`) |
| `LDM` writeback, ARM7 | none | Same |
| `STM`, ARM9 | stores the old base | Same |
| `STM`, ARM7 | old base if first in list, else new | Same, "checkme" (`src/ARMInterpreter_LoadStore.cpp:510`) |
| Thumb `STMIA` with base in list | | "TODO: check" (`src/ARMInterpreter_LoadStore.cpp:769`) |
| Empty list | base ±0x40; ARMv4 also transfers R15 | Differs in `A_LDM`: base unchanged |

### DMA and timers

| Point | Documentation | Reference |
|---|---|---|
| DMA start | GBATEK (GBA DMA): wait 2 cycles after setting enable | Differs: no start delay; "TODO: re-add initial NS delay" (`src/DMA.cpp:49`) |
| DMA timing | main RAM to main RAM makes every access nonsequential | tables in `src/DMA_Timings.cpp`; TODOs for GBA slot and fixed or decrementing addresses, and a "not sure" rule for resuming after preemption (`src/DMA.cpp:45-50,242,330,377,420,508`) |
| DMA start modes 6 (GBA slot) and ARM7 wireless | exist | logged as unimplemented (`src/DMA.cpp`, `WriteCnt`) |
| Timers | reload copied on overflow and on the 0→1 start edge; count-up ignores the prescaler | Same (`src/NDS.cpp:1652-1745`) |

Scheduling granularity matters for exact matching. The reference advances the ARM9 to the next
event or at most 64 system cycles, then runs the ARM7 up to the same point, and adds up timers
after each slice (`src/NDS.cpp:52,833-838,976-1040,1697-1710`). Cross-CPU and timer IRQ
visibility follows from that slicing, not from the hardware.

### GXFIFO and 3D

| Point | Documentation | Reference |
|---|---|---|
| Full FIFO | CPU stalls until there is room | stall with a 64-entry overflow queue (`src/GPU3D.cpp:1665-1684`, `src/GPU3D.h:186`, `src/NDS.cpp:1487-1508`) |
| GXFIFO DMA | starts below half full, 112 words | Same (`src/DMA.cpp`, `Start`) |
| Command cost, test results | per-command cycle counts | "results should probably not be presented immediately" and unemulated GPU hangs (`src/GPU3D.cpp:80-87`) |
| Clipping, normalisation, W=0, 1-dot polygons | | open TODOs (`src/GPU3D.cpp:40-55,910-954,1326-1352`) |
| Some registers | | `0x04000320` returns 46, "TODO" (`src/GPU3D.cpp:2597,2641`); matrix stack pointer resets "CHECKME" (`src/GPU3D.cpp:2704,2784,2862`) |
| Software rasteriser edge cases | | `src/GPU3D_Soft.cpp:559,787,815,839,1089,1444,1486,1503,1811` |

### SPU

| Point | GBATEK | Reference |
|---|---|---|
| Start delay | PSG/noise 1 sample, PCM 3, ADPCM 11 | Same (`src/SPU.cpp:462-470,535-545`) |
| Hold flag, capture addition modes and their overflow bugs | documented | Differs: not implemented (`src/SPU.cpp:39-41,865,881`) |

### Other places the reference says it is unsure

- Power-on values: `src/NDS.cpp:425-431`; writes to IF: `src/NDS.cpp:3390,4060`.
- Unmapped register reads: `src/NDS.cpp:3058`.
- Touchscreen and SPI transfer edge cases: `src/SPI.cpp:140,217,444,504,514,532`.
- 2D: 128-tall sprite overflow (`src/GPU2D_Soft.cpp:1087`); VCount writes during 3D rendering
  (`src/GPU.cpp:1383-1385`).

This list comes from a keyword search (`TODO`, `checkme`, `hack`, `not sure`, `guess` and similar)
over the DS core files. It excludes DSi, JIT, GPU renderers other than software, and cartridge
code, and it cannot find unmarked differences.

## Upstream changes after the reference

39 commits follow `94f9bf534cdd` up to `068ef39083b4` (2026-12-10). Those that change emulated
behaviour include a VCount write hang fix (`b3dd988`), a wireless power-down change (`10a173b`),
a VRAMSTAT fix (`c69c1ce`), a FreeBIOS IRQ wait fix (`1124603`) and a square root fix
([497aa6c](https://github.com/melonDS-emu/melonDS/commit/497aa6c), `src/NDS.cpp:1882`).

A port has to reproduce the reference's 64-bit square root overflow, which none of these tests
triggers. For input `0xC000000000000000` the reference gives `0xDDB3D743` where the correct
result is `0xDDB3D742` (computed from the algorithm, not run).

## Tests not reviewed

[Polyrastertest](https://github.com/Jaklyy/polyrastertest),
[DS Memory Cycle Counter](https://github.com/DesperateProgrammer/DSMemoryCycleCounter),
[an ARM9 CPU test by StrikerX3](https://gist.github.com/StrikerX3/739b1dd54aebf77d5021dec8939dced3)
and the timing tests on the
[emulation wiki](https://emulation.gametechwiki.com/index.php/NDS_Tests).
