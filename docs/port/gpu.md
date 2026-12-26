# GPU port map: video hardware, 2D engines, 3D geometry and the software rasteriser

Reference: melonDS commit `94f9bf5`. All `file:line` cites are relative to its `src/`.
Scope: `GPU.cpp/h`, `GPU_Soft.cpp/h`, `GPU_ColorOp.h`, `GPU2D*.cpp/h` (not OpenGL), `GPU3D.cpp/h`, `GPU3D_Soft.cpp/h`.
`GPU3D_Texcache.cpp/h` is **not used** by the software path (no reference to it from `GPU.cpp`, `GPU3D.cpp`, `GPU3D_Soft.cpp` or `GPU_Soft.cpp`), so it is not ported.

Words marked **[inferred]** are conclusions drawn from the code that were not run or tested.

Each of parts A-E numbers its sections 1 state, 2 interface, 3 exact behaviour, 4 differences from hardware, 5 hot path, 7 tests; section 6 (size, file split, order) is combined for all of them in part G.

"Cycles" means system-clock cycles (33.51 MHz, the ARM7 clock). "Line" means the scheduler's line counter unless it says `VCount`.

Contents: [0 Top risks](#0-the-things-most-likely-to-break-an-exact-match) · [1 Timing](#1-frame-and-line-timing) · [A GPU core](#a-gpu-core-display-timing-vram-registers-capture-control) · [B Output stage](#b-output-stage-compositor-display-modes-capture-master-brightness) · [C 2D engines](#c-2d-engines) · [D Geometry](#d-3d-geometry-engine) · [E Rasteriser](#e-3d-software-rasteriser) · [F Skipping work](#f-what-may-be-skipped-cached-or-deferred) · [G Port order](#g-size-file-split-and-order)

---

## 0. The things most likely to break an exact match

| # | Trap | Where | Visible in |
|---|---|---|---|
| 1 | The command FIFO, pipe, stall queue and every pipeline counter must be cycle-exact; `FlushRequest` freezes the cycle budget (325 cycles are only paid after VBlank). | `GPU3D.cpp:693-790, 2062-2074, 2358-2390` | timestamps, `GXSTAT`, IRQ/DMA timing |
| 2 | VRAM flat copies can go **stale**: clearing a bank's dirty bits for one region drops them for every region. Reading VRAM directly would be "more correct" and would not match. | `GPU.cpp:1394-1456` | video |
| 3 | Display capture with a destination offset marks the wrong dirty chunks when it wraps (unmasked index, out of bounds into the next bank's bitfield). | `GPU_Soft.cpp:278-306` | video |
| 4 | Engine A OBJ extended palette with F **and** G mapped reads G alone, not F\|G (bit numbers off by one in the slow reader). | `GPU.h:735-743` | video |
| 5 | Drawing a line mutates savestate fields `Win0Active`/`Win1Active` bit 1. Skipping drawing changes state. | `GPU2D.cpp:671-715` | savestate |
| 6 | 3D textures and texture palettes are a **snapshot taken at VCount 215**; texture RAM written afterwards does not affect that frame. | `GPU.cpp:1168-1171`, `GPU3D_Soft.cpp:1746-1766` | video |
| 7 | A shadow-mask polygon that fails the alpha test returns before stepping its edges, so its edges stay where they were. | `GPU3D_Soft.cpp:836-837, 935-936` | video |
| 8 | Perspective interpolation mixes `s32` and `u32`: the multiply and shift are **unsigned**. | `GPU3D_Soft.h:146-155` | video |
| 9 | A polygon's W-buffer flag comes from the **previous** `SWAP_BUFFERS`; its texture parameter and palette are the values current at submission, its `PolygonAttr` the value latched at `BEGIN`. | `GPU3D.cpp:1295`, `GPU3D.cpp:2042-2051` | video, savestate |
| 10 | A savestate stores renderer-independent junk that must still be computed: `HiresPosition` for every vertex, `RenderPolygonRAM` indices, FIFO entries (3 padding bytes each). | `GPU3D.cpp:150-161, 303-546` | savestate |
| 11 | A strip polygon with a vertex beyond the far plane (and attr bit 12 clear) is not rejected: it is built from the two reused vertices alone. | `GPU3D.cpp:793-925` | `state`, video |

---

## 1. Frame and line timing

Constants: line = 355×6 = 2130 cycles, HBlank begins at 48+256×6 = 1584, nominal frame = 263 lines (`GPU.cpp:32-34`).
One scheduler event, `Event_LCD`, alternates `StartScanline(line)` → (+1584) `StartHBlank(line)` → (+546) `StartScanline(line+1)` or `FinishFrame(line+1)` (`GPU.cpp:1141-1183, 1337`). The delays are periodic (added to the previous event time, not to "now").

`NDS::RunFrame` calls `GPU.StartFrame()`, which calls `StartScanline(0)` **directly**, then runs until `TotalScanlines != 0` (`NDS.cpp:976-980`, `GPU.cpp:1128-1139`). `FinishFrame` schedules nothing further (`GPU.cpp:1185-1196`). A run woken from sleep skips `StartFrame` once (`NDS.cpp:974-978`).

The event's `line` parameter counts 0,1,2…; `VCount` normally equals it but software can overwrite `VCount`. The frame ends when **`VCount`** is 262 or 511 at HBlank (`GPU.cpp:1179`), so `TotalScanlines` varies.

### 1.1 `StartScanline(line)`, in order (`GPU.cpp:1217-1338`)

1. Clear both HBlank flags.
2. `VCount = 0` if `line == 0`, else `(VCount+1) & 0x1FF`.
3. 2D A then B `UpdateWindows(VCount)` (window Y flags), using `VCount` **before** any pending override.
4. `VCount` 2…193: start DMA mode 3 (ARM9); `VCount == 194`: stop mode 3.
5. If `VCount < 192 && RunFIFO`: schedule `Event_DisplayFIFO` with delay 32. A non-periodic event counts from the **current CPU's timestamp**, not from the line start (`NDS.cpp:1143-1149`): in normal dispatch that is the ARM7 timestamp + 32. The direct `StartScanline(0)` from `StartFrame` uses whichever CPU ran last (`CurCPU`, not saved; 0 on a zeroed heap before the first frame).
6. `VCount == 0`: if `DISPCAPCNT` bit 31, `CaptureEnable = true`, `CheckCaptureStart()`.
7. `VCount == 192`: VBlank flag + IRQ for ARM9 then ARM7 (`SetDispStatIRQ`, edge-triggered); capture end; `DispFIFO` pointers = 0; `Finish3DRendering()` (wait for the render thread); set VBlank flags; stop DMA mode 4; start DMA ARM9 mode 1, ARM7 mode 0x11; `GPU3D.VBlank()` (sort and swap, D.3.8); renderer `VBlank` (empty); if capturing, clear `DISPCAPCNT` bit 31 and `CaptureEnable`.
8. `VCount == 262`: clear VBlank flags.
9. Apply a pending `VCount` write: `VCount = NextVCount`.
10. For each CPU: if `VCount == VMatch`, `SetDispStatIRQ(cpu, 2)` else clear flag bit 2.
11. Schedule `StartHBlank(line)`.

Consequences (copy them): skipping the 261→262 transition leaves the VBlank flag set, so the next VBlank IRQ is suppressed (`GPU.cpp:1066-1079, 1231-1233`). Writing `DISPSTAT` does not re-check the match until the next line (`GPU.cpp:1365-1374`). A `VCount` write sets `AbortFrame` when it differs from the previous **`NextVCount`**, not from `VCount` (`GPU.cpp:1387-1391`). A 32-bit write to `0x04000004` by either CPU writes `DISPSTAT` **and** `VCOUNT` (`val>>16`, even when that is 0), so it always arms a `VCount` override (`NDS.cpp:3453-3455, 4099-4100`). ARM7 `DISPSTAT` writes go to `DispStat[1]`.

### 1.2 `StartHBlank(line)`, in order (`GPU.cpp:1141-1183`)

1. Set HBlank flags. `reset = (VCount == 262)`.
2. 2D A, B `UpdateRegistersPreDraw(reset)`.
3. `VCount < 192`: if `line < 192` `DrawScanline(line)`; if `line < 191` `DrawSprites(line+1)`; then start DMA mode 2 (ARM9 HBlank DMA).
   else `VCount == 215`: `Start3DRendering()`.
   else `VCount == 262`: `DrawSprites(0)`.
4. 2D A, B `UpdateRegistersPostDraw(reset)` (all 263 lines, including VBlank).
5. HBlank IRQ per CPU if `DISPSTAT` bit 4 (every line, not edge-triggered).
6. Schedule `StartScanline(line+1)` or `FinishFrame(line+1)`.

`FinishFrame`: swap framebuffers; `TotalScanlines = lines`; if `AbortFrame`, `Restart3DRendering()` and clear it (`GPU.cpp:1185-1196`).

### 1.3 Which mid-line writes take effect when

A line is composed all at once at cycle 1584 of that line. There is no dot-level emulation.

| State | Sampled | So a write during line N before HBlank… |
|---|---|---|
| Most 2D registers, palette, BG VRAM, VRAM mapping | at draw (HBlank of N) | applies to line N |
| HBlank IRQ handlers and HBlank DMA | run after the draw | apply to line N+1 |
| `DISPCNT` BG enables (bits 8-12) | `latch[2 HBlanks ago] & current` (`GPU2D.cpp:568-573`) | disable applies on N, enable on N+2 |
| `DISPCNT` OBJ enable (bit 12) | composition also needs `LayerEnable` bit 4 (`latch[2 ago] & current`); sprite drawing needs only `OBJEnable` = `latch[1 ago] & current`, one line early (`GPU2D.cpp:571-572`, `GPU2D_Soft.cpp:238`) | sprite pixels: disable on N, enable on N+2. OBJ window (follows only the drawing): disable on N+1, enable on N+2 |
| `DISPCNT` forced blank (bit 7) | `latch[2 ago] \| current` | set applies on N, clear on N+2 |
| Window Y1/Y2 | start of line, equality only (`GPU2D.cpp:658-669`) | applies from N+1 |
| Window X, `WININ/OUT`, blend registers, BG scroll | at draw | N |
| Affine reference (`BGX/Y`) | write stores it; copied to the internal value in PreDraw (not while BG mosaic holds the row) (`GPU2D.cpp:575-585`) | N |
| Sprites: OAM, OBJ VRAM, `DISPCNT` OBJ mapping bits, vertical OBJ mosaic | at HBlank of N-1 (`DrawSprites(N)`) | applies to line N+1 |
| Horizontal OBJ mosaic size | at composition of N (`ApplySpriteMosaicX`, `GPU2D_Soft.cpp:953`) | N |
| Sprite palettes and OBJ extended palettes | at composition of N | N |
| 3D line pixels and 3D X scroll (`BG0HOFS`) | at draw (`GetLine`) | N |
| 3D polygons, 3D render registers | latched at VBlank, rendered at `VCount` 215 | next frame |
| Master brightness, display mode, capture source/size | at draw | N |

---

## A. GPU core (display timing, VRAM, registers, capture control)

### A.1 State (`GPU.h:616-815`)

Saved, section `GPUG`, 676,778 payload bytes (computed from the save code and equal to the section length in a real state). Order as written (`GPU.cpp:205-286`):

| Fields | Bytes |
|---|---|
| `ScreensEnabled`, `ScreenSwap` (bool→u8) | 2 |
| `VCount` u16, `VCountOverride` u8, `NextVCount` u16, `TotalScanlines` u16 | 7 |
| `DispStat[2]`, `VMatch[2]` (u16) | 8 |
| `DispFIFO[16]` u16, `ReadPtr`, `WritePtr` (u8), `DispFIFOBuffer[256]` u16 | 546 |
| `MasterBrightnessA`, `B` (u16) | 4 |
| `CaptureCnt` u32, `CaptureEnable` u8 | 5 |
| `Palette[2048]`, `OAM[2048]` | 4096 |
| VRAM A,B,C,D 128K; E 64K; F,G 16K; H 32K; I 16K (in that order) | 671,744 |
| `VRAMCNT[9]`, `VRAMSTAT` | 10 |
| Maps (u32 bank masks): LCDC, ABG[32], AOBJ[16], BBG[8], BOBJ[8], ABGExtPal[4], AOBJExtPal, BBGExtPal[4], BOBJExtPal, Texture[4], TexPal[8], ARM7[2] | 356 |

Not saved:

| Field | Size | Kind |
|---|---|---|
| `VRAMPtr_{ABG,AOBJ,BBG,BOBJ}` (`[32],[16],[8],[8]`) | pointers | derived from the maps (`GPU.cpp:274-295`) |
| Flat copies: ABG 512K, BBG 128K, AOBJ 256K, BOBJ 128K, ABG/BBG ext pal 32K each, AOBJ/BOBJ ext pal 8K each, Texture 512K, TexPal 128K | 1.7 MiB | cache, but see A.3.3 |
| Tracking sets: one `u16 Mapping[]` per flat copy (`GPU.h:35-53`) | 86 u16 | cache history; reset to 0x8000 |
| `VRAMDirty[9]`, 256 bits each (512-byte grain) | 288 | cache history |
| `OAMDirty`, `PaletteDirty` | u32 ×2 | only used by GPU renderers; reset to 0x3 / 0x5F |
| `RunFIFO` | bool | recomputed by `StartFrame` |
| `VRAMCaptureBlockFlags[16]`, `VRAMCBF_*` | | GPU renderers only; drop |

`Reset` does **not** touch `MasterBrightnessA/B`, `DispFIFO*`, `DispFIFOBuffer`, `CaptureCnt`, `CaptureEnable` (`GPU.cpp:127-198`); they have no initialisers either (`GPU.h:627-636`), so their power-on value is heap contents. The comparison harness zero-fills the heap, so **zero them**.

### A.2 Interface

- Callers: `NDS` (memory maps, I/O, frame loop, savestate, power), DMA start checks, `ARM` (GDB only).
- Calls out: `NDS.SetIRQ`, `CheckDMAs`, `StopDMAs`, `ScheduleEvent`; the two 2D engines; `GPU3D.VBlank`; the renderer (`DrawScanline`, `DrawSprites`, `Start/Finish/Restart3DRendering`, `SwapBuffers`, `Pre/PostSavestate`) (`GPU.h:833-876`).
- Events: `Event_LCD` (id 0; functions StartHBlank=0, StartScanline=1, FinishFrame=2), `Event_DisplayFIFO` (id 4) (`GPU.cpp:36-41, 80-86`). Due events run in id order from a snapshot mask, so on a tie LCD runs before the FIFO event, and an event scheduled during dispatch waits for the next pass (`NDS.cpp:841-863`).
- Power: `SetPowerCnt(POWCNT1)`: bit 1 → engine A, bit 9 → engine B, bit 3 → geometry, bit 2 → rendering, bit 15 → screen swap (`GPU.cpp:1048-1063`). Also called at the end of every state load (`NDS.cpp:759-761`); with rendering off this **overwrites the just-loaded `Render*` registers** (`GPU3D.cpp:163-180, 549-555`).

### A.3 Exact behaviour

#### A.3.1 VRAM mapping (`GPU.cpp:586-1045`)

Each region table entry is a bit mask of banks (A=bit 0 … I=bit 8). Mapping ORs the bank's bit in; unmapping clears it. A write to `VRAMCNT_x` first masks the value, returns early if unchanged, then unmaps the old and maps the new.

| Bank | Value mask | MST and destinations (`ofs` = bits 3-4) |
|---|---|---|
| A, B | `0x9B` | 0 LCDC; 1 ABG `ofs*128K`; 2 AOBJ `(ofs&1)*128K`; 3 texture slot `ofs` |
| C, D | `0x9F` | 0 LCDC; 1 ABG; 2 ARM7 WRAM slot `ofs&1`; 3 texture slot; 4 C→BBG, D→BOBJ (all 128K); 5-7 nothing |
| E | `0x87` | 0 LCDC; 1 ABG 0-64K; 2 AOBJ 0-64K; 3 TexPal slots 0-3; 4 ABGExtPal slots 0-3 |
| F, G | `0x9F` | 0 LCDC; 1 ABG, 2 AOBJ at 16K entry `(ofs&1)+((ofs&2)<<1)` **and** that+2; 3 TexPal slot same formula; 4 ABGExtPal slots `(ofs&1)*2`, +1; 5 AOBJExtPal |
| H | `0x83` | 0 LCDC; 1 BBG 16K entries {0,1,4,5}; 2 BBGExtPal slots 0-3 |
| I | `0x83` | 0 LCDC; 1 BBG {2,3,6,7}; 2 BOBJ all 8; 3 BOBJExtPal |

Quirks:
- C/D: `VRAMSTAT`'s bit is cleared **before** the unchanged-value check, so rewriting the same ARM7-mapping value clears the status bit while the mapping stays (`GPU.cpp:657-662`). Upstream later fixed this; keep it.
- Mapping C/D to ARM7 marks the whole bank dirty once (`GPU.cpp:718`); ARM7 writes themselves set no dirty bits (`GPU.h:474-493`).

#### A.3.2 CPU access (`GPU.h:156-573`)

- 2D regions: fast path when exactly one bank is in the 16K entry, else **reads OR all mapped banks** and **writes go to all of them**; unmapped reads 0, writes are lost.
- Bank offsets are masked by the region (e.g. F/G `&0x3FFF`, so they mirror inside a 32K window); the region select for ARM9 is `addr & 0x00E00000` (`NDS.cpp:2007-2014`).
- LCDC: switch on `addr & 0xFF8FC000`; mirrors every 1 MiB; banks not in LCDC mode read 0.
- ARM7: bank chosen by `(addr>>17)&1`, ORed if both C and D are there.
- ARM9 **8-bit writes** to palette, VRAM and OAM are dropped (`NDS.cpp:2176-2185`); ARM7 8-bit VRAM writes work.
- Palette and OAM read 0 and ignore writes when the engine's `POWCNT1` bit is off (`NDS.cpp:2001-2004, 2016-2019`).

#### A.3.3 Flat copies and dirty tracking: what is observable

The 2D engines and the rasteriser never read VRAM banks for tiles, maps, bitmaps, extended palettes or textures; they read flat copies refreshed just before use by `DeriveState` + `CopyLinearVRAM` (`GPU.cpp:1394-1510`, `GPU.h:757-783`). Standard palettes and OAM are read directly.

`DeriveState(mappings)`: for each entry, if the mapping differs from the last one seen, the whole entry is dirty; else OR in the dirty bits of each mapped bank. Then **clear the whole dirty field of every bank that appears in this region**. Mapping granularity: ABG/BBG/AOBJ/BOBJ/TexPal 16K, Texture 128K, ext palettes 8K.

Observable consequences (video output, and capture into VRAM):

1. **Stale data.** Bank X seen by consumer P; moved to LCDC and written (dirty bits set); mapped to consumer Q, which refreshes and clears X's dirty bits; mapped back to the same P entry without P having looked in between. P sees the same mapping and no dirty bits: it keeps the old bytes (`GPU.cpp:1401-1452`; reproduced by running the core: ABG, then LCDC write, then AOBJ refresh, then ABG again shows the old value).
2. **Refresh timing matters.** Engine copies are refreshed only when that engine draws a line (not when disabled or forced blank, `GPU2D_Soft.cpp:121-158`), OBJ VRAM only in `DrawSprites`, textures only at `VCount` 215. So the history of which consumer looked when is part of the behaviour.
3. **Capture wrap bug.** `dstaddr = (offset<<14) + line*width` (u16 units). The write pointer is masked to `0xFFFF`; the dirty index `(dstaddr*2)/512` is not (`GPU_Soft.cpp:278-306`). Only width 256 can pass 255: size 2 (128 lines) with offset 3 from line 64, and size 3 (192 lines) with offset 3 from line 64 or offset 2 from line 128. The highest index is 383. The C++ is out of bounds for the bank's 256-bit field but stays inside `VRAMDirty[9]` (`GPU.h:676`, 32 bytes per bank, destination ≤ D): the reference build sets bit `index-256` of the **next** bank (confirmed by running it). Effects: the wrapped chunks of the destination stay clean, so a consumer that had the bank before and gets the same entry mapping back without having looked in between shows the **old pixels in those lines** (e.g. texture: capture with the bank in LCDC and remap it before the next line 215); the next bank only gets an extra refresh of chunks that did not change.
4. **AOBJ ext palette** (`GPU.h:735-743`): the slow reader tests bit 4 → F and bit 5 → G, but F is bit 5 and G bit 6. One bank mapped uses the fast path and is correct. Both mapped: result is G only. 
5. A flat entry with no bank is filled with zeros.

A port may read banks directly only if it reproduces 1-4; the simplest exact design keeps the same copies and the same `DeriveState` calls.

None of this is in the savestate. After a load everything is zeroed and marked unseen (`GPU.cpp:99-125, 304-309`).

#### A.3.4 Display registers owned here (`GPU.cpp:353-518`)

| Address | 8-bit write | 16-bit | 32-bit |
|---|---|---|---|
| `0x04000064` `DISPCAPCNT` | byte masks `1F,1F,3F,EF` | `&0x1F1F`; hi `&0xEF3F` | `&0xEF3F1F1F` |
| `0x04000068` display FIFO | `68`: `FIFO[wp] = v*0x0101`; `6A`: `FIFO[wp+1] = v*0x0101`; `6B`: `wp=(wp+2)&15`; `69` ignored | `68` sets `[wp]`; `6A` sets `[wp+1]`, advances | both, advances |
| `0x0400006C` / `106C` master brightness | low `&0x1F`, high `&0xC0` | `&0xC01F` | `&0xC01F` |

Reads: `64/66` and `6C/106C` only; everything else 0. There are two read paths: `NDS`'s switch sends 8/16/32-bit `0x60-0x6C/0x106C` cases here or to `GPU3D` before the generic 2D ranges (`NDS.cpp:2821-2828, 2910-2914, 3035-3038`).

`DISPSTAT` write: read-only bits `0x47`; `VMatch = (DispStat>>8) | ((DispStat & 0x80)<<1)` (`GPU.cpp:1365-1374`). `VCount` write: `NextVCount` merged by byte mask, applied at next line start (`GPU.cpp:1376-1392`).

#### A.3.5 Main-memory display FIFO (`GPU.cpp:1082-1125, 1135, 1259-1260`)

`RunFIFO` is decided once per frame: engine A display mode 3, or capture source B = FIFO with a mode that uses B, or a DMA in mode 4. Each visible line: event at +32 (`x=0`), then every 48 cycles with `x += 8`: if `x>0` sample (at `x==8`: 5 entries to offset 0; else 8 entries to `x-11`); while `x<256` trigger DMA mode 4 and reschedule; at 256 sample 3 to offset 253. The FIFO is 16 u16; the read pointer wraps; nothing checks for underrun.

### A.4 Known differences from hardware to keep

- VCount-write effects on 3D and DMA are unmodelled (`GPU.cpp:1383-1385`).
- Rendering timing: register latch and draw both happen at HBlank although hardware starts ~48 cycles into the line (`GPU.cpp:1148-1157`); 3D renders "instantly" at line 215.
- `DISPCAPCNT` changed mid-capture is read live (`GPU.cpp:1599`).

### A.5 Hot path and speed

Per access: the VRAM bank-mask dispatch. Per line: six-plus `DeriveState` calls.
- `DeriveState` can be replaced by a per-region "anything changed?" flag **only if** the clear-on-read semantics above are preserved exactly (same bits cleared at the same calls).
- The capture-block flag machinery (`GPU.cpp:565-573, 1513-1741`, `GPU.h:101-154`) has no effect with the software renderer (`GPU_Soft.h:49-50`): delete it, keeping only `CaptureEnable`.

### A.7 Test hooks

| Test | Exercises | Comparer columns |
|---|---|---|
| rockwrestler `mem-vramcnt`, `mem-wramcnt` | mapping, LCDC, readback | `vram`, `mainram`, `fb_*` |
| ROM loop: write `VCOUNT`, read `DISPSTAT`, count VBlank IRQs | A/1.1 ordering | `io`, `sys_ts`, `events` |
| Capture offset 3, 256×192, then show the bank through a BG | stale flat (A.3.3.3) | `fb_*`, `vram` |
| Map F+G as OBJ ext palette, draw one 8bpp sprite | A.3.3.4 | `fb_*` |

---

## B. Output stage (compositor, display modes, capture, master brightness)

`GPU_Soft.cpp` (455 lines), `GPU_ColorOp.h`.

### B.1 State
Not saved: `Framebuffer[2 buffers][2 screens]` of 256×192 u32 (786,432 B; zeroed by `Reset`, `GPU_Soft.cpp:49-60`), `BackBuffer`, `Output2D[2][256]`, `Output3D` pointer (`GPU_Soft.h:44-73`).

### B.2 Interface
Called by `GPU` (A.2). `DrawSprites` runs both engines (`GPU_Soft.cpp:160-164`). The host reads the front buffer (`BackBuffer^1`).

### B.3 Exact behaviour

`DrawScanline(line)` (`GPU_Soft.cpp:95-158`):
1. Destination row = **scheduler** `line`; A goes to the top screen if `ScreenSwap`, else bottom.
2. Content line = `VCount`. (The `VCount >= 192` white branch cannot be reached through `StartHBlank`'s guard.)
3. `Output3D = GetLine(VCount)`; 2D A; 2D B; A output; B output; capture if `CaptureEnable`.
4. If `ScreensEnabled` (sampled at frame start) expand 6→8 bits, else fill `0xFF000000`.

A output, mode = `DISPCNT` bits 16-17 (`GPU_Soft.cpp:166-227`):

| Mode | Source | Master brightness |
|---|---|---|
| 0 | `0x3F3F3F` | **not applied** |
| 1 | composed 2D line | applied |
| 2 | LCDC bank (bits 18-19) at `VCount*256`; 0 if not in LCDC | applied |
| 3 | `DispFIFOBuffer` | applied |

B looks only at `DISPCNT` bit 16, so it has modes 0 (white, no brightness) and 1 only; 2 and 3 act as 0 and 1 (`:229-250`). VRAM/FIFO colour: `r=(c&0x1F)<<1, g=(c&0x3E0)>>4, b=(c&0x7C00)>>9`.

Master brightness (`:405-426`): mode = bits 14-15 (3 does nothing), factor = bits 0-4 clamped to 16.

Colour maths on 6-bit channels packed `0x00BBGGRR` (`GPU_ColorOp.h:27-78`):

| Operation | Per channel | Used with |
|---|---|---|
| Blend4 | `(a*eva + b*evb + 8) >> 4`, clamp 63 | alpha blend, semi-transparent and bitmap sprites |
| Blend5 (3D) | `eva=((v1>>24)&0x1F)+1, evb=32-eva`; `(a*eva+b*evb+16)>>5`; `eva==32` returns `v1` unchanged, flags and all | 3D layer |
| Brighten | `a + ((((63-a)*f) + bias) >> 4)` | 2D bias 8, master bias 0 |
| Darken | `a - (((a*f) + bias) >> 4)` | 2D bias 7, master bias 15 |

Expansion (`GPU_Soft.cpp:428-444`): `out = (c << 2)` with red and blue exchanged, then `out |= (out & 0xC0C0C0) >> 6`, alpha `0xFF` (BGRA).

Display capture (`GPU_Soft.cpp:252-403`), after the screen line is produced:
- Size bits 20-21: 0 = 128×128, else 256×(64,128,192). Lines ≥ height do nothing. The line used is `VCount`.
- Destination bank bits 16-17 must be in LCDC mode, else nothing.
- Source A: bit 24 ? raw 3D line : composed 2D engine A line (before brightness and display mode).
- Source B: bit 25 ? FIFO buffer : the LCDC bank of `DISPCNT` bits 18-19 (if in LCDC) at `line*256`, plus `bits26-27 << 14` when display mode ≠ 2; offset masked to `0xFFFF`.
- To 15-bit: `(val>>1)&0x1F, (val>>9)&0x1F, (val>>17)&0x1F`, A alpha = top byte ≠ 0.
- Mode bits 29-30: 0 = A; 1 = B (zeros if no B); 2,3 = `((A*aA*eva) + (B*aB*evb) + 8) >> 4`, clamp 31, `eva, evb` ≤ 16; alpha = `(eva>0 ? aA : 0) | (evb>0 ? aB : 0)`. With no source B only the A term is used (modes 2,3).
- Capture changes **emulated memory** (VRAM bytes). `CaptureCnt` bit 31 clearing does not depend on pixels.

### B.4 Differences from hardware
White fill for off-range lines is a guess (`GPU_Soft.cpp:129-134`); eva/evb clamp is "checkme" (`GPU_Soft.cpp:347`).

### B.5 Hot path
Per line per screen: 256-pixel copy, brightness, expansion. All three are per-pixel independent and vectorise. Expansion could be folded into composition when no capture is active.

### B.7 Tests
Capture each mode into a bank and read it back (`vram`); brightness and display modes 0-3 (`fb_top`, `fb_bottom`).

---

## C. 2D engines

`GPU2D.cpp/h` (registers, windows, latches), `GPU2D_Soft.cpp/h` (pixels). Profiling puts this at 27-34% of all reference CPU time.

### C.1 State

Per engine, section `GP2A`/`GP2B`, **145 bytes** each, in this order (`GPU2D.cpp:142-187`):

| Fields | Bytes |
|---|---|
| `DispCnt` u32, `DispCntLatch[3]` u32 | 16 |
| `LayerEnable`, `OBJEnable`, `ForcedBlank` u8 | 3 |
| `BGCnt[4]`, `BGXPos[4]`, `BGYPos[4]` u16 | 24 |
| `BGXRef[2]`, `BGYRef[2]`, `XRefInternal`, `YRefInternal`, `XRefReload`, `YRefReload` s32 ×2 each | 48 |
| `BGRotA..D[2]` s16 | 16 |
| `Win0Coords[4]`, `Win1Coords[4]`, `WinCnt[4]` | 12 |
| `BGMosaicSize[2]`, `OBJMosaicSize[2]`, `BGMosaicY`, `BGMosaicYMax`, `OBJMosaicY` | 7 |
| `BGMosaicLatch`, `OBJMosaicLatch` (u8), `BGMosaicLine`, `OBJMosaicLine` u32 | 10 |
| `BlendCnt`, `BlendAlpha` u16, `EVA`, `EVB`, `EVY` u8 | 7 |
| `Win0Active`, `Win1Active` | 2 |

Not saved: `Enabled` (from `POWCNT1`). `Reset` leaves `BlendAlpha` uninitialised although it is readable and saved (`GPU2D.cpp:94-140`); zero it. `EVA` resets to 16, mosaic latches to true.

Renderer scratch per engine, not saved (`GPU2D_Soft.h:54-90`): `BGOBJLine[512]` u32, `WindowMask[256]`, `OBJLine[256]` u32, `OBJWindow[256]`, `NumSprites`, `MosaicTable[16][256] = x % (m+1)`. **`OBJLine`, `OBJWindow`, `NumSprites` carry data from the previous HBlank** to composition.

### C.2 Interface
`Read/Write8/16/32` from `NDS`; `UpdateWindows`, `UpdateRegistersPre/PostDraw` from `GPU` (1.1, 1.2); renderer `DrawScanline`, `DrawSprites`. No events, no IRQs. Reads: palette, OAM, flat VRAM, `VCount`, 3D line.

### C.3 Exact behaviour

#### C.3.1 Register access (`GPU2D.cpp:189-542`)
- Readable: `DISPCNT`, `BGCNT`, `WININ/OUT`, `BLDCNT`, `BLDALPHA`. Everything else reads 0. 32-bit reads other than `DISPCNT` are two 16-bit reads.
- `DISPCNT` writes work even when the unit is powered off; engine B masks with `0xC0B1FFF7`. Other registers ignore writes when powered off.
- `BG0HOFS` (engine A) also goes to the 3D X scroll, even when 2D is off; in the 8- and 16-bit paths the 2D scroll is updated too.
- `BGXRef`/`YRef` write: replace the half (a low-half write does nothing else) and copy to the reload value. A high-half or 32-bit write ORs ones into bits 28-31 **if bit 27 is set; if it is clear, bits 28-31 stay as written** (`GPU2D.cpp:410-411, 518-520`), which shows in the savestate and in the pixels.
- Window bytes: `0x40` = X2, `0x41` = X1, `0x44` = Y2, `0x45` = Y1; window 1 is `0x42/0x43` and `0x46/0x47`.
- `BLDCNT`: the 16/32-bit path masks `0x3FFF`; the **8-bit write of `0x51` does not mask** the high byte, and the 8-bit write of `0x50` is `(BlendCnt & 0x3F00) | val`, clearing bits 14-15.
- `EVA/EVB/EVY` clamp to 16 on write; `BlendAlpha` keeps the masked raw value.
- No 8-bit writes to the affine parameters `0x20-0x3F`.

#### C.3.2 Per-line counters (`GPU2D.cpp:562-669`)
Skipped entirely when the unit is off.
- PreDraw: shift `DispCntLatch`; compute `LayerEnable`, `OBJEnable`, `ForcedBlank` (table 1.3). If `BGMosaicLatch`, `BGMosaicLine = VCount`. For BG2/3: copy `BGXRef` to internal unless that BG has mosaic and the latch is false. If `DISPCNT` bit 12: OBJ mosaic row counter `OBJMosaicY` (if reset (`VCount` 262) or `== size`: 0 and set `OBJMosaicLatch`; else `++ & 0xF` and clear it; a size lowered mid-frame makes it run to 15 and wrap). Then, bit 12 or not, if latched, `OBJMosaicLine = reset ? 0 : VCount+1`. Sizes come from `MOSAIC` bits 4-7 (BG) and 12-15 (OBJ).
- PostDraw: BG mosaic counter `BGMosaicY` compares against a **latched** size copy: if reset or `== BGMosaicYMax`, reload `BGMosaicYMax` from `MOSAIC`, zero the counter, set `BGMosaicLatch`; else `++ & 0xF` and clear it (PreDraw of the next line sees this). For BG2/3 **only if enabled**: at reset `BGXRef = reload`, else `+= BGRotB`, `BGYRef += BGRotD`.
- Window Y (`UpdateWindows`): `line & 0xFF`; `== Y2` clears bit 0, else `== Y1` sets it. Persists across frames.

#### C.3.3 Line composition order
`DrawScanline` (`GPU2D_Soft.cpp:117-162`): unit off → fill `0xFF000000` (A) or `0xFF3F3F3F` (B); forced blank → `0xFF3F3F3F`; else refresh flats and compose.

`DrawScanline_BGOBJ` (`:306-358`):
1. Backdrop = palette entry 0 (B: offset `0x400`), flag `0x20`; green's low bit = colour bit 15. Second layer = 0.
2. Window mask: if `DISPCNT & 0xE000` compute, else all `0xFF`.
3. `ApplySpriteMosaicX` (rewrites `OBJLine`).
4. For priority 3 down to 0: BG3, BG2, BG1, BG0, then sprites of that priority (`:190-304`). Each opaque pixel pushes the previous top down to the second layer (`DrawPixel`, `:361-369`).
5. Per pixel colour effect on (top, second).

Modes by `DISPCNT & 7`:

| Mode | BG0 | BG1 | BG2 | BG3 |
|---|---|---|---|---|
| 0 | text/3D | text | text | text |
| 1 | text/3D | text | text | affine |
| 2 | text/3D | text | affine | affine |
| 3 | text/3D | text | text | extended |
| 4 | text/3D | text | affine | extended |
| 5 | text/3D | text | extended | extended |
| 6 | 3D only | – | large | – |
| 7 | text/3D | text | – | – |

"3D" means engine A with `DISPCNT` bit 3. Mode 6 and 7 are not rejected for engine B.

Window mask (`:671-715` in `GPU2D.cpp`): start `WinCnt[2]`; OBJ window (bit 15) → `[3]`; window 1 (bit 14) → `[1]`; window 0 (bit 13) → `[0]`, later wins. For windows: scanning `i` 0..255, `i==X2` clears active bit 1, else `i==X1` sets it; inside when both bits. Bit 1 persists into the next line.

Colour effect (`GPU2D_Soft.cpp:45-115`): top flags = `val1>>24`; second-target bit = `0x10` if second is a sprite (`0x80`), `0x01` if 3D (`0x40`), else its own BG bit.
1. Top is sprite-blend and second is a target: bitmap sprite → `eva = flags&0x1F, evb = 16-eva`; else `EVA/EVB`. Blend4.
2. else top is 3D and second is a target: Blend5.
3. else, if `BLDCNT` first-target matches and window bit 5: effect = `BLDCNT` bits 6-7 (alpha needs a target; up; down).
Paths 1 and 2 ignore the window's effect-enable bit.

#### C.3.4 Backgrounds
Palettes for standard colours are read live; extended palettes and tile/map data come from flats (A.3.3). All VRAM addresses are masked by the region (`0x7FFFF` A, `0x1FFFF` B).

| Type | Notes (`GPU2D_Soft.cpp`) |
|---|---|
| Text (`:386-556`) | Y = `BGYPos + (BGCnt bit 6 ? BGMosaicLine : line)` — the bit alone selects the mosaic line. X scroll u16. Engine A adds `DISPCNT` bits 24-26 (char base) and 27-29 (screen base), ×64K. 8bpp uses the extended palette only with `DISPCNT` bit 30: slot = `bgnum`, or `bgnum+2` for BG0/1 with `BGCNT` bit 13. Colour index 0 transparent. With mosaic, pixel `x` takes `xoff - table[x]`. |
| Affine (`:559-645`) | 128-1024 px; wrap bit 13; 8-bit map, 8bpp, standard palette. Reference from the internal registers; X mosaic subtracts `table[i]*A` and `*C`. |
| Extended (`:648-853`) | `BGCNT` bit 7: bitmap (128×128, 256×256, 512×256, 512×512), base `(BGCNT&0x1F00)<<6` without `DISPCNT` offsets; bit 2 = 16-bit direct colour (bit 15 = opaque) else 256-colour. Bit 7 clear: 16-bit map with flips and ext palette slot `bgnum`. |
| Large (`:855-935`) | 512×1024, 1024×512, 512×256, 512×512; base 0; BG2 parameters; 256-colour. |

Mosaic for BG is only applied when `BGCNT` bit 6 **and** horizontal size > 0 select the mosaic template (the `DoDrawBG` macro); vertical behaviour comes from the counters in C.3.2.

#### C.3.5 Sprites (`GPU2D_Soft.cpp:938-1545`)
- **No per-line sprite or cycle limit.** All 128 OAM entries are processed in index order; there is no overflow flag or collision status.
- Drawn one line ahead for `line+1` (0 at `VCount` 262). Off unit: returns early and **keeps** the old buffers. `OBJEnable` 0: buffers cleared, nothing drawn (`:1024-1115`).
- Visible if `((line - y) & 0xFF) < boundheight` (unsigned compare); `x` is sign-extended 9 bits; skipped if `x <= -boundwidth`. Sizes from `(attr0>>14) | ((attr1&0xC000)>>12)`; shape 3 gives 8×8.
- Vertical mosaic (not OBJ-window sprites): `y = (OBJMosaicLine - y) & 0xFF`, 0 if ≥ `boundheight` (the doubled height for double-size sprites).
- Priority (`DrawSpritePixel`, `:1117-1142`): an opaque pixel wins if nothing opaque is there or its priority is strictly lower (so lower OAM index wins ties). A **transparent** pixel over a non-opaque one still rewrites the mosaic and priority flags (and marks the entry as a sprite).
- Window sprites (mode 2) only set `OBJWindow` for opaque pixels.
- Semi-transparent (mode 1) and bitmap (mode 3) flags drive the colour effect; bitmap alpha `attr2>>12`: 0 = not drawn, else +1.
- Bitmap: visible when colour bit 15; 1D (`DISPCNT` bit 6): boundary 128 or 256 bytes (bit 22), and nothing is drawn if bit 5 is also set; 2D: 128- or 256-pixel sheet (bit 5).
- Tiled: 1D (bit 4) boundary `32 << DISPCNT[20:21]`, else 2D with 1 KiB rows. 8bpp ext palette if `DISPCNT` bit 31, else standard.
- Rotscale: parameters A, B, C, D at OAM halfwords `idx*16+3, +7, +11, +15` (`GPU2D_Soft.cpp:1149, 1183-1186`); sample only if `(u32)rotX < width && (u32)rotY < height`.
- Palette and ext-palette lookups happen at composition time (`InterleaveSprites`, `:984-1009`).
- Horizontal mosaic (`:938-982`) is a pass over the finished `OBJLine`: a new latch when the counter is 0, or current or latched pixel lacks the mosaic flag, or current priority < latched; counter wraps when it equals the size.

### C.4 Differences from hardware to keep
- Sprite Y overflow for 128-tall sprites unchecked (`GPU2D_Soft.cpp:1087`).
- Whether affine references advance on non-affine BGs is unknown (`GPU2D.cpp:640-641`).
- Master brightness, capture and FIFO live outside the engines on hardware (`GPU2D.cpp:84-87`).

### C.5 Hot path and speed

Per line, per engine: flat refresh; 512-word clear; up to 4 BG loops with a two-layer push per pixel; up to 5×256 sprite scans in `InterleaveSprites`; 256 `ColorComposite` calls; per-pixel window test.

Safe speed-ups (none changes a byte of output or state):

| Idea | Limit |
|---|---|
| Specialise composition: no blending/brightness, no window, no 3D → copy the top layer. Test `BlendCnt`, sprite and 3D flags per line. | Sprite and 3D blending ignore the effect bit; a line with any semi-transparent/bitmap sprite or 3D pixel needs the general path. |
| SIMD for text BG rows (8 pixels per tile), layer push with masks, colour maths, output expansion. | Keep `DrawPixel`'s two-layer semantics. |
| One pass over `OBJLine` recording which priorities exist instead of testing all of them. | Keep order: sprites of priority p go **after** BG0 of priority p. |
| Skip layers hidden everywhere by the window mask. | `Win?Active` bit 1 must still be updated (C.1). |
| Reuse a line whose inputs are unchanged since last frame. | Inputs: all registers in 1.3, palette, OAM, the flats, `OBJLine`, the 3D line, mosaic and affine counters. Needs write tracking on palette/OAM too. |

Per-pixel work has no timing side effects, so any reordering inside one line is allowed. Across lines, a line may be drawn later only if nothing it reads changes first (section F).

### C.7 Tests

| Smallest input | Checks |
|---|---|
| armwrestler and rockwrestler result screens | smoke test of 2D and display output (`fb_*`) |
| One BG per type, one screen each, fixed registers | C.3.4 |
| Overlapping sprites with equal priority, transparent front pixel, mosaic on | C.3.5 |
| Window with `X1 > X2`, `X1 == X2`, then disable and re-enable windows | bit-1 carry (`state`, `fb_*`) |
| Toggle `DISPCNT` layer bits from HBlank IRQ | latches (`fb_*`) |

---

## D. 3D geometry engine

`GPU3D.cpp` (2921 lines), `GPU3D.h`.

### D.1 State

Section `GP3D`, **1,572,848 payload bytes** (computed from the save code, equal to the section length in a real state), in save order (`GPU3D.cpp:303-546`):

| Fields | Bytes |
|---|---|
| `CmdFIFO` (occupied, read, write u32; 256×8), `CmdPIPE` (same, 4×8) | 2060 + 44 |
| `NumCommands`, `CurCommand`, `ParamCount`, `TotalParams`, `NumPushPopCommands`, `NumTestCommands` u32 | 24 |
| `DispCnt` u32, `AlphaRefVal`, `AlphaRef` u8, `ToonTable[32]` u16, `EdgeTable[8]` u16 | 86 |
| `FogColor`, `FogOffset` u32, `FogDensityTable[32]` u8, `ClearAttr1/2` u32 | 48 |
| `Render*` copies: DispCnt, AlphaRef, Toon, Edge, FogColor, FogOffset, FogShift, `FogDensityTable[34]`, ClearAttr1/2; `RenderXPos` u16 | 141 |
| `ZeroDotWLimit`, `GXStat` u32 | 8 |
| `ExecParams[32]`, `ExecParamCount`, `CycleCount` s32, `Timestamp` u64 | 144 |
| `MatrixMode`, Proj/Pos/Vec/Tex matrices (s32[16]) | 260 |
| Stacks: Proj[16], Pos[32][16], Vec[32][16], Tex[16]; 3 pointers | 4236 |
| `Viewport[6]` u32, `PosTestResult[4]` s32, `VecTestResult[3]` s16 | 46 |
| `VertexNum`, `VertexNumInPoly`, `NumConsecutivePolygons` | 12 |
| `TempVertexBuffer[4]`, `LastStripPolygon` index | 260 |
| `CurRAMBank`, `NumVertices`, `NumPolygons`, `NumOpaquePolygons`, `FlushRequest`, `FlushAttributes` | 24 |
| `VertexRAM[12288]`, 64 bytes each | 786,432 |
| `PolygonRAM[4096]`, 188 bytes each | 770,048 |
| `CmdStallQueue` (64×8) | 524 |
| `VertexPipeline`, `NormalPipeline`, `PolygonPipeline`, `VertexSlotCounter`, `VertexSlotsFree` | 20 |
| `RenderNumPolygons`, `RenderPolygonRAM[2048]` indices (`0xFFFFFFFF` = null) | 8196 |
| `CurVertex` s16[3], `VertexColor` u8[3], `TexCoords`, `RawTexCoords` s16[2], `Normal` s16[3] | 23 |
| `LightDirection` s16[4][3], `LightColor` u8[4][3], material colours u8[3]×4 | 48 |
| `UseShininessTable` u32, `ShininessTable[128]` | 132 |
| `AbortFrame`, `GeometryEnabled`, `RenderingEnabled` (u32), `PolygonMode`, `PolygonAttr`, `CurPolygonAttr`, `TexParam`, `TexPalette` | 32 |

Vertex (64 B saved): `Position[4]` s32, `Color[3]` s32, `TexCoords[2]` s16, `Clipped` u32, `FinalPosition[2]`, `FinalColor[3]`, `HiresPosition[2]` s32.
Polygon: 10 vertex indices, `NumVertices`, `FinalZ[10]`, `FinalW[10]`, `WBuffer`, `Attr`, `TexParam`, `TexPalette`, `FacingView`, `Translucent`, `IsShadowMask`, `IsShadow`, `Type`, `VTop`, `VBottom`, `YTop`, `YBottom`, `XTop`, `XBottom`, `SortKey`.

FIFO entry = 8 bytes: u32 param, u8 command, **3 padding bytes saved raw** (`GPU3D.h:122-131`, `FIFO.h:41-48`). Zero them; the comparer zeroes the reference's.

Not saved: `ClipMatrix`, `ClipMatrixDirty` (recomputed on load), `Polygon::Degenerate` (recomputed: any `W==0` or `YBottom>192`), `SpecRecip[4]` (s32; **not reset by `Reset`** either), `RenderFrameIdentical` (forced false by every load **and save**; with geometry and rendering powered, `VBlank` recomputes it before line 215 reads it, so this has no effect then).

Power-on: `Reset` clears matrix stacks 0-30 only, so entry 31 of `PosMatrixStack`/`VecMatrixStack` keeps old contents (zero under a zeroed heap) (`GPU3D.cpp:182-301`). `ZeroDotWLimit = 0xFFFFFF`, `VertexSlotsFree = 1`.

### D.2 Interface
- In: register reads/writes from `NDS` (`0x04000060`, `0x320-0x6A3`); `Run()` after every ARM9 slice (`NDS.cpp` run loop) and on `GXSTAT` reads; `CyclesToRunFor()` while the ARM9 is stalled; `VBlank()`; `CheckFIFOIRQ` after `IF` writes; `CheckFIFODMA` from DMA.
- Out: `NDS.GXFIFOStall/Unstall` (sets `CPUStop_GXStall`; halts ARM9 or stalls its DMAs, `NDS.cpp:1487-1506`), `SetIRQ/ClearIRQ(IRQ_GXFIFO)`, `CheckDMAs(0, 0x07)`.
- No scheduler events. Time is `ARM9Timestamp >> ARM9ClockShift`.

### D.3 Exact behaviour

#### D.3.1 Ports and FIFO (`GPU3D.cpp:1665-1732, 2511-2547, 2823-2918`)
- Only 32-bit writes reach `0x400-0x43F` (packed commands) and `0x440-0x5CB` (command `= (addr & 0x1FC) >> 2`); 8/16-bit writes are ignored. `0x320-0x3FF` writes need rendering on, `0x400-0x6FF` geometry on. `0x060` has no 8-bit case.
- Packed unpacking (`GPU3D.cpp:2511-2547`): the first word holds four command bytes, lowest first. A command with parameters queues one entry per parameter word. A command without parameters is queued **at once, during the write that reaches it** (the command word itself, or the last parameter of the command before it), with that word as its parameter (ignored by execution, saved in the FIFO). Zero bytes queue nothing, except that a command word that is entirely zero queues one NOP (first slot).
- Write: if FIFO empty and PIPE not full → PIPE; else FIFO; if FIFO full → 64-entry stall queue (silently dropped beyond that) and stall, **without** updating `GXStat` or counters.
- `GXStat` bit 27 set on any accepted entry; bit 14 and `NumPushPop` for `0x11/0x12`; bit 0 and `NumTest` for `0x70-0x72` — counted per **entry**, so a 3-entry box test counts 3 and is decremented by 3 on execution.
- Read: take from PIPE; when PIPE level ≤ 2 move up to 2 from FIFO, drain the stall queue while the FIFO has room, unstall if empty, then check FIFO DMA (level < 128) and IRQ.
- Reading an empty FIFO returns the previous entry without change (`FIFO.h`).
- IRQ is level-like: `GXStat>>30` 1 = level < 128, 2 = empty; set or clear accordingly (`GPU3D.cpp:2393-2411`).

#### D.3.2 Cycle accounting (`GPU3D.cpp:693-790, 2338-2390`)
- `Run`: if geometry off, or `FlushRequest`, or (PIPE empty and not busy): just set `Timestamp` and return. Else `CycleCount -= elapsed` (s32); while `CycleCount <= 0` and PIPE non-empty: refresh bits 14/0, `ExecuteCommand`. Then if drained: `FinishWork(-CycleCount)` if busy (clears bit 27 only when all pipelines reach 0), else `CycleCount = 0`.
- `AddCycles(n)`: add to `CycleCount`; drain `VertexPipeline`; drain `PolygonPipeline`, advancing `VertexSlotCounter` and shifting `VertexSlotsFree` right once per 9 cycles; on completion slots = 1.
- `NextVertexSlot()` (vertex command with no free slot): step by `(9 - counter) + 1`, then 9, until a slot bit appears.
- `StallPolygonPipeline(delay, nonstall)`: if polygon pipeline busy, pay `PolygonPipeline + delay` and zero all pipelines; else `AddCycles(VertexPipeline - nonstall + 1)` if `VertexPipeline > nonstall`, or `AddCycles(NormalPipeline + 1)`. In that case `NormalPipeline` is **not** zeroed.
- Entry delays before a command (`GPU3D.h:147-177`): vertex commands: if `VertexSlotsFree` bit 0 is set they cost 1 and leave it set; else `NextVertexSlot()`, which clears the bit it finds. "Delayed 6": `VertexPipeline>2 ? VP-1 : NP+1`. "Delayed 8": `VP>0 ? VP+1 : NP+1`. "Delayed 4": `NP+1`. All then zero `NormalPipeline`.
- `SWAP_BUFFERS` sets `CycleCount = 325` and resets pipelines. Because `Run` returns early while `FlushRequest` is set, that debt is paid **after** VBlank.

#### D.3.3 Commands (`GPU3D.cpp:105-140` parameter counts; `:1734-2336` execution)

| Cmd | Params | Entry delay | Extra cycles | Quirks |
|---|---|---|---|---|
| 10 mode | 1 | D4 | – | `p&3` |
| 11 push | 0 | D4 | 16 | Proj/Tex: SP is 1 bit, error bit 15 if already 1. Pos/Vec: error if SP>30, store at `SP&31`, SP `& 63` |
| 12 pop | 1 | D4 | Proj 35, Tex 17, else 35 | offset is signed 6 bits; Tex ignores it |
| 13 store / 14 restore | 1 | D4 | 16 / Proj 35, Tex 17, else 35 | error if index > 30 but still access |
| 15 identity | 0 | D4 | Proj 18, Tex 0, Pos 18 | mode 2 also vector |
| 16/17 load 4×4/4×3 | 16/12 | D4 on first | Proj 18, Tex 10/7, Pos 18 | |
| 18/19/1A mult | 16/12/9 | D4 | `35−n` (Tex `33−n`, mode 2 `65−n`), n = 16/12/9 | |
| 1B scale | 3 | D4 | 32, Tex 30, 32 | **never** applies to vector matrix |
| 1C translate | 3 | D4 | 32, Tex 30, mode 2 62 | |
| 20 colour | 1 | D6 | – | |
| 21 normal | 1 | D4 | via lighting | 10-bit signed ×3 |
| 22 texcoord | 1 | D4 | – | texgen mode 1: `s = (S*T[0] + t*T[4] + T[8] + T[12]) >> 12` in s32 (`t` with `T[1],T[5],T[9],T[13]`), stored s16; every other mode copies the raw values |
| 23 vertex | 2 | slot | | |
| 24-28 vertex | 1 | slot | | 24: 10-bit `<<6`; 28: sign-extended delta, s16 wrap |
| 29/2A/2B | 1 | D8 | – | 2B `&0x1FFF`; 29 takes effect at next `BEGIN` |
| 30/31 materials | 1 | D6 | 3 | bit 15: 30 sets vertex colour; 31 enables shininess table |
| 32 light dir | 1 | stall(9,2) | 5 | |
| 33 light colour | 1 | D8 | 1 | |
| 34 shininess | 32 | D8 | – | 128 bytes |
| 40 begin / 41 end | 1 / 0 | stall(1,0) / D8 | – | 40 latches `PolygonAttr`, resets strip |
| 50 swap | 1 | D4 | =325 | D.3.2 |
| 60 viewport | 1 | D8 | – | y flipped: `y0=(191-y)&0xFF`, `w=(x1-x0+1)&0x1FF`, `h=(y0-y1+1)&0xFF` |
| 70 box | 3 | stall(11,0) | 254 | D.3.7 |
| 71 pos / 72 vec | 2 / 1 | D8 / D6 | 5 / 4 | pos test overwrites `CurVertex` |

Every command with more than one parameter word (16-1C, 23, 34, 70, 71) pays its entry delay on the first word and `AddCycles(1)` on each further word before the last (`:2099-2130`). Parameters accumulate in `ExecParams` across entries regardless of command id; the command of the entry that reaches its own count runs (`:2099-2130`). Unknown commands: D4, no effect.

#### D.3.4 Matrices and numbers (`GPU3D.cpp:559-689`)
- s32 fixed 20.12, column-major. Products: four `s64` terms summed, `>>12`, **truncated to s32**. Translate: `m[12+i] += (s64 sum)>>12`, truncated. The reference is built with `-fwrapv`, so all overflows wrap.
- `Clip = Position × Projection`, recomputed lazily on use (`:682-689`).

#### D.3.5 Vertices and lighting (`GPU3D.cpp:1340-1529`)
- Position = `(x*C + y*C + z*C + 0x1000*C) >> 12` in s64, stored s32. Colour `(c<<12)+0xFFF`. Texgen mode 3 adds `(v·TexMatrix) >> 24` to the raw coords (s16). Texgen mode 2 works in the `NORMAL` command: `s = RawS + ((N·(T[0],T[4],T[8])) >> 21)`, `t` likewise with `T[1],T[5],T[9]`, in s64, stored s16.
- Strips: triangle strip swaps the first two on odd polygons; quad strip swaps the last two; vertices rotate through `TempVertexBuffer`. `NumConsecutivePolygons` counts rejected polygons too. Then `VertexPipeline = 7; AddCycles(3)`.
- Lighting (`GPU3D.cpp:1453-1529`), `N` = the three signed 10-bit normal components, `M` = vector matrix. All in 32 bits, wrapping:
  - `n[c] = ((N0*M[c] + N1*M[4+c] + N2*M[8+c]) << 9) >> 21` (arithmetic shift).
  - `v[c] = Emission[c] << 14` (u32). Then for each light `i` enabled in the latched attribute:
    - `dot = Σk (Dir[i][k]*n[k]) >> 9`.
    - If `dot > 0`: `d = s11(dot)`; `v[c] += (Diffuse[c]*Light[i][c]*d) & 0xFFFFF`; `x = s11(dot + n[2])`, `x = ((x*x) >> 10) & 0x3FF`, `level = ((x*SpecRecip[i]) >> 8) - 512`; if `level < 0` then 0, else sign-extend from 14 bits and clamp 0..511. Else `level = 0`.
    - With the shininess table on, `level = table[level >> 2] << 1` (also when `dot <= 0`).
    - `v[c] += (Specular[c]*level + (Ambient[c] << 9)) * Light[i][c]`.
  - colour = `min(v[c] >> 14, 31)`. `NormalPipeline = 7`, `AddCycles(max(number of enabled lights, 1))`.
- Light direction command: `-(dir·Vec >>12)` wrapped to 11 bits; `SpecRecip = den ? (1<<18)/den : 0` with `den = 512 - ((dir·Vec row2)<<9 >>21)`.

#### D.3.6 Polygon submission (`GPU3D.cpp:935-1338`), in order
1. Pipeline: `PolygonPipeline = 8`, one slot taken, `VertexSlotsFree = 0b11110`.
2. Cull: cross product of `(v0−v1)` and `(v2−v1)` over (x, y, w), differences in s32, products s64, then all three `>>= 4` while any does not fit s32; `dot` with v1. `facing = dot <= 0`. Reject `dot < 0` without attr bit 7 and `dot > 0` without bit 6; `dot == 0` is never culled. Every rejection (cull, clip, RAM full, one-dot) breaks the strip.
3. Strip reuse: if there is a previous strip polygon with exactly 3 (triangles) or 4 (quads) vertices and the two shared ones are not `Clipped`, they become vertices 0 and 1 and clipping starts at vertex 2 (`clipstart = 2`). Shared indices in the previous polygon: triangle strip (0,2) if `NumConsecutivePolygons` is even, (2,1) if odd; quad strip (3,2). Saved `Type` = 1 for a triangle with two vertices of equal clip coordinates before clipping, else 0.
4. Clip against Z, then Y, then X (`:793-925`). Each axis is two passes, first `v > W`, then `v < -W` on the first pass's output. A pass keeps vertices below `clipstart` and walks the rest in order: an inside vertex is copied; an outside one is replaced by up to two intersections, **first towards its previous neighbour, then towards its next**, each only if that neighbour is inside (neighbours wrap over the whole polygon). Intersection: `a` = the outside vertex, `b` = its inside neighbour; `num = Wa - plane*va` (computed in **s32**, then widened), `den` = `num - (Wb - plane*vb)` in s32; attributes and `W` = `a + (b-a)*num/den` truncating toward zero, then the clipped coordinate = `plane*W`. A vertex (index ≥ `clipstart`) beyond the far plane without attr bit 12 makes the Z stage return 0 vertices; **the Y and X stages still run, and with `clipstart = 2` they return 2**, so such a strip polygon is not rejected: it is built from the two shared vertices only. After each plane, colours `c = (c & ~0xFFF) + 0xFFF`. The clip buffers hold 10 vertices (`:824, 937`). Convex input stays within that; a non-planar or self-intersecting quad can reach 11 in one stage (seen with random input), which writes out of bounds in the reference. A port must not crash there and cannot be expected to match.
5. Reject if no vertices, or ≥2048 polygons, or >6144 vertices (sets `DISP3DCNT` bit 13).
   If clipping leaves a count other than the previous polygon's 3 or 4, the two shared vertices are copied into two new vertex RAM slots first; the 6144 test counts all `nverts`, shared ones included.
6. Per new vertex: `W &= 0xFFFFFF`; screen coords in **u32**: `x = ((X+W) * vpw) / (2W) + vpx` (both halved first if `W > 0xFFFF`), `y` likewise from `-Y+W` with `Viewport[5]` (height) and `Viewport[3]`; `W==0` gives 0; then `x &= 0x1FF`, `y &= 0xFF`. `HiresPosition` (no halving): `x = ((((s64)(u32)(X+W) * vpw) << 4) / (2W) + (vpx<<4)) & 0x1FFF`, `y` likewise `& 0xFFF`; the `u32` sum makes negative values huge. Kept unchanged when `W==0`.
7. One-dot: without attr bit 13, reject if all vertices share a pixel and every `W > ZeroDotWLimit` (unsigned compare).
8. Pipeline: quad 35 (slots `0b11100` strip, `0b11110` else), otherwise 26 (`0b1000`, `0b1110`); the test is "exactly 4 vertices" after clipping.
9. Record: `Attr` = latched attr; `TexParam`, `TexPalette` = current; translucent = format 1 or 6, or 0 < alpha < 31; shadow mask = `(attr & 0x3F000030) == 0x30`; shadow = mode 3 and not mask. `FinalColor = c>>12`, then `(c<<4)+0xF` if non-zero.
10. `VTop` = first vertex with the smallest y (strictly smaller wins; start `YTop = 192`, `XTop = 256`, index 0); `VBottom` = the largest y, a tie won only by a strictly larger x (start 0). Degenerate if any `W==0` or `ybot > 192`; `SortKey = (ybot<<8)|ytop`, `+0x10000` if translucent; `WBuffer = FlushAttributes & 2` **of the last swap**.
11. `W` normalised to 16 bits: `wsize` = smallest multiple of 4 with `W >> wsize == 0` for all vertices; `wsize < 16`: `FinalW = W << (16-wsize)`, else `W >> (wsize-16)`. Z = `FinalW` shifted back by the same amount (W-buffer) or `((((s64)Z*0x4000)/W)+0x3FFF)*0x200` truncated to s32 (`0x7FFE00` if `W==0`), clamped to `0..0xFFFFFF`.

#### D.3.7 Tests and reads (`GPU3D.cpp:1532-1661, 2550-2684`)
- Box test: corners with s16 wrap, transform, clip each of 6 faces with the normal clipper (uses the latched far-plane bit), `GXSTAT` bit 1 on the first face with vertices left.
- Vec test: 10-bit vector × vector matrix `>>9`, then sign-fold from bit 12.
- `GXSTAT` read calls `Run()` first. Byte reads exist for `0x600-0x603` only; 16-bit: `0x60`, `0x320` (= 46), `0x600/602`, `0x604` polygons, `0x606` vertices, `0x630-634`; 32-bit adds `0x620-62C`, `0x640-67F` clip matrix, `0x680-6A0` vector matrix 3×3.
- `DISP3DCNT` write: keep `val & 0x4FFF`, bits 12-13 are write-1-to-clear. `0x601` bit 7 clears the stack error and resets projection and texture SP. `ZeroDotWLimit = (v&0x7FFF)*0x200 + 0x1FF`.
- `AlphaRef = (DISP3DCNT & 4) ? AlphaRefVal : 0`, recomputed on writes to `0x060` and `0x340`. A write to `GXSTAT` bits 30-31 (32-bit `0x600`, 16-bit `0x602`, 8-bit `0x603`) calls `CheckFIFOIRQ` at once.
- `RenderFogDensityTable` has 34 entries: `[0] = t[0]`, `[1..32] = t`, `[33] = t[31]`.

#### D.3.8 VBlank (`GPU3D.cpp:2425-2500`)
If geometry and rendering are on: with a pending flush and polygons, list opaque then translucent (submission order), then **stable** sort by `SortKey`: all polygons, or only the opaque ones if flush bit 0 (manual translucent order). Without a flush, set `RenderFrameIdentical` by comparing `DispCnt, AlphaRef, ClearAttr1/2, FogColor, FogOffset*0x200`, edge, fog and toon tables (not the X scroll, not texture memory). Latch all `Render*`. Then, if flush pending (even with rendering off): swap banks, zero counts, clear `FlushRequest`. A flush with zero polygons sets `RenderNumPolygons = 0` and leaves the list.

### D.4 Differences from hardware to keep
`GPU3D.cpp:34-103` (header notes), `:910-914` (W=0 and 1-dot), `:953-954` (normalisation is a guess), `:1352` (colour through clipping), `:1644` (vec test side effects), `:2042-2045` (unfinished polygon would hang hardware), `:2597` (`0x320` returns 46), `:2704` (texture stack reset).

### D.5 Hot path and speed
Per ARM9 slice: `Run` early-out. Per command: FIFO pop with DMA/IRQ checks. Per vertex: one 4×4 transform. Per polygon: cull, clip, divide.
- SIMD for transforms and lighting; skip clipping when all vertices are inside.
- Do **not** batch commands across `Run` calls: `GXSTAT`, FIFO level, IRQ, DMA and stall points are all cycle-visible.
- Nothing here depends on pixels; it cannot be skipped headless.

### D.7 Tests
No bundled test ROM covers 3D **[inferred from the test list]**. Write small ROMs: each command then poll `GXSTAT` with a timer (cycle table, `io`/`mainram`); flood the FIFO by DMA (stall path, `arm9_ts`); degenerate geometry (W=0, far-plane crossing, 1-dot, huge matrices) and compare `state`.

---

## E. 3D software rasteriser

`GPU3D_Soft.cpp` (1852), `GPU3D_Soft.h` (514). About 1% of reference CPU time in 2D-only scenes, 8-10% with 3D (sampled).

### E.1 State
Nothing saved. `ColorBuffer`, `DepthBuffer`, `AttrBuffer`: u32 × 2 layers × 258×194 each (1,201,248 B total); `StencilBuffer[512]`, `PrevIsShadowMask`, `ScrolledLine[256]`, 2048-entry edge-walking list, `FrameIdentical` (**no initialiser**; zero it) (`GPU3D_Soft.h:435-514`). Buffers **persist between frames**.

### E.2 Interface and threading
- `RenderFrame` (VCount 215): refresh texture and palette flats; `FrameIdentical = !textureChanged && RenderFrameIdentical`; render unless identical, or post the render thread (`GPU3D_Soft.cpp:1746-1766`).
- `FinishRendering` (VCount 192): wait for the thread unless `AbortFrame` (`GPU3D_Soft.cpp:1740-1744`).
- `RestartFrame` (after an aborted frame or wake from sleep): restarts the thread; in unthreaded mode does nothing (`GPU3D_Soft.cpp:1768-1772, 48-96`).
- `GetLine(n)` (each visible line draw): zero if `AbortFrame`; threaded: wait one semaphore count; apply `RenderXPos` (9 bits, shift with zero fill) at read time (`GPU3D_Soft.cpp:1807-1850`).
- Pre/PostSavestate: wait for and then re-post a threaded render (`GPU_Soft.cpp:73-85`).

**Threaded vs unthreaded.** The thread reads only latched `Render*`, the sorted list (in the bank geometry is not writing) and the flats taken at 215, so a normal frame is identical. It can differ in: (a) after `RestartFrame` (only the threaded path re-renders, with the current list and registers); (b) after a state load (below); (c) if rendering is powered off mid-frame (registers reset while the thread runs); (d) `GetLine` counts one semaphore post per call, so unusual `VCount` sequences can desynchronise or block it. Port the unthreaded behaviour first; it is what the comparer's `state` hash requires.

**First frame after a load.** Loading zeroes the flats (`GPU.cpp:304-311`) and buffers are not saved.
- Unthreaded: the frame shown first is whatever the colour buffer already held (zeros in a fresh process), because this frame's render at line 215 happened before the state was taken. Next `VCount` 215 everything is dirty, so it fully re-renders.
- Threaded: `PostSavestate` renders the restored list immediately with **zeroed textures and palettes**, unless the renderer's `FrameIdentical` flag (not saved, kept from before the load) is set.
So continuing and reloading differ for that frame; match the reference's load behaviour, not the continuing one.

### E.3 Exact behaviour

#### E.3.1 Frame loop (`GPU3D_Soft.cpp:1397-1412, 1712-1738`)
Skip degenerate polygons; set up the rest once; for each y 0..191 render polygons **in list order** if `y >= YTop && (y < YBottom || (y == YTop && YBottom == YTop))`; the final pass for line y−1 runs after line y is drawn (edge marking reads the row below).

#### E.3.2 Clear (`GPU3D_Soft.cpp:1623-1710`)
- Depth = `(ClearAttr2 & 0x7FFF)*0x200 + 0x1FF`, attr = polygon id (bits 24-29 of `ClearAttr1`) plus fog bit 15. Colour: each 5-bit channel `c ? 2c+1 : 0`, alpha = `ClearAttr1` bits 16-20 (0-31).
- Border rows and columns: top layer only, colour 0, clear depth and id (no fog bit). **The bottom layer is never cleared.** Stale contents do not reach the picture: with AA on, every edge-flagged top pixel got its flags from an opaque edge write that first pushed the old pixel down, and with AA off the bottom layer is never output (checked by filling it with random data before each frame). The one reader of possibly stale data is a shadow mask's lower-layer depth test, which only sets stencil value 2 and so only changes what happens to the bottom layer. Across frames that can reach the screen (F.2 item 6).
- `DISP3DCNT` bit 14: screen pixel (x, y) reads texture-flat halfwords at `0x40000` (colour) and `0x60000` (depth) `+ (((yoff+y) & 0xFF) << 9) + (((xoff+x) & 0xFF) << 1)`, offsets = `ClearAttr2` bits 16-23 and 24-31. Colour expands as above, alpha = bit 15 ? 31 : 0; depth = `(d & 0x7FFF)*0x200 + 0x1FF`; fog = `d` bit 15; polygon id from `ClearAttr1`.

#### E.3.3 Edges (`GPU3D_Soft.h:230-431`, `GPU3D_Soft.cpp:604-709`)
- Left chain goes forward through the vertex list for front-facing polygons, backward otherwise; right chain the other way.
- Slope: `ylen==0` → 0; `ylen==xlen && xlen!=1` → `0x40000`; else `abs((x1-x0) * ((1<<18)/ylen))` (18-bit fraction; 1/y first). X-major if `> 0x40000` (`Inc` below). Negative edge: `x1 < x0`.
- Accumulator `dx`: a start value from the table, plus `(y - y0) * Inc`, then `+= Inc` per line.

  | Edge | X-major, not negative | X-major, negative | other, `Inc != 0` | `Inc == 0` |
  |---|---|---|---|---|
  | left | `0x20000` | `Inc - 0x20000 + 0x40000` | not negative 0, negative `0x40000` | 0 |
  | right | `Inc - 0x20000` | `0x60000` | not negative 0, negative `0x40000` | 0 |

- The Y interpolator of an edge runs from `y0-1` to `y1-1` when `Inc >= 0x40000` (not `>`) and `side XOR negative` (side: left 0, right 1).
- X = `x0 + (dx>>18)` (negative: `x0 - (dx>>18)`), clamped to `[x0, x1-1]`, to `[x1, x0-1]` if negative, or to `x0` if `x1 == x0`. Zero-height polygons use two dummy vertical edges at the min/max x of vertices 0, 1, n−1.
- A vertical right edge is pulled 1 px left (if the left is not vertical or the span is non-zero, and `xend != 0`).
- If `xstart > xend`, edges are swapped and use different fill rules (`GPU3D_Soft.cpp:999-1045`).
- AA coverage and edge span length (`GPU3D_Soft.h:321-402`):
  - Y-major: length 1. `Inc == 0`: 31 (0 if swapped). Else `cov = ((dx>>9) + (Inc>>10)) >> 4`; 31 instead if `(cov>>5) != (dx>>18)`; `cov &= 31`; then `31 - cov` if `side XOR negative` is 0 (swapped: if it is 1).
  - X-major: length = `(dx>>18) - ((dx-Inc)>>18)` if `side XOR negative`, else `((dx+Inc)>>18) - (dx>>18)`. `startx = dx>>18`; negative: `startx = xlen - startx`; right side: `startx = startx - length + 1`. `start = ((((startx<<10)+0x1FF) * ylen) / xlen) & 0x3FF`, with `0x3FF` → 0; `incr = ((ylen<<10)/xlen) & 0x3FF`. `xlen` = width of the clamp range, `ylen = y1-y0`.
  - "side" is the slope's own side, also when edges are swapped. Swapped: the span length used is 1, but a right slope still computes `start` with its real length (only right slopes use the length there).
  - Use: each **opaque pixel drawn** on an X-major edge takes `cov = min(acc>>5, 31)` in the left part, `max(31 - (acc>>5), 0)` in the right part, then `acc += incr` (`acc` starts at `start`). Opaque interior pixels with edge flags (top or bottom line) get 31.
  - Wireframe skips the interior except on the top and bottom lines.

Fill rules, opaque, not swapped (`GPU3D_Soft.cpp:1047-1069`): left edge filled if slope ≤ 1 or negative, bottom line of an X-major edge beside a flat bottom, or both edges identical and overlapping; right edge filled if X-major positive, vertical, or the bottom case. All edges filled when AA or edge marking is on, when translucent with blending on, or wireframe. Swapped rules differ (`GPU3D_Soft.cpp:1029-1036`); shadow-mask lines repeat the logic separately (`GPU3D_Soft.cpp:787-829`).

#### E.3.4 Interpolation (`GPU3D_Soft.h:74-227`)
- Linear if `w0==w1` and both have low bits clear (`0x7E` along edges, `0x7F` across spans), else perspective: factor = `num/den` in u32 (0 if `den == 0`), with `x` counted from the start, `num = (x*w0n) << shift`, `den = x*w0d + (xdiff-x)*w1d`, all wrapping at 32 bits. Edges: `shift` 9, `w0n = w0>>1`, `w0d = (w0 + ((w0 & ~w1) & 1))>>1`, `w1d = w1>>1`. Spans: `shift` 8, `w0n = w0d = w0`, `w1d = w1`; a span runs from `xstart` to `xend+1`, with W taken from the edges.
- Attribute: `y0 + ((y1-y0)*factor >> shift)` or the mirrored form for `y0>y1`; evaluated as **u32** and an unsigned shift. Linear form uses s64 division.
- Z: W-buffer uses the same factor in s64 (also when the attributes are linear). Z-buffer is linear with `r = (1<<22)/xdiff`: `disp` = the positive difference, `n` = `x` or `xdiff-x`, `base` = the smaller end. Edges: halve `disp` `k` times until `<= 0x3FF`, then `base + ((((s64)disp*n*r) >> 22) << k)`. Spans: `base + (((s64)(disp>>9) * n * r) >> 13)`.

#### E.3.5 Pixels (`GPU3D_Soft.cpp:377-602, 939-1395`)
- Depth tests: less-than; front-facing "less or equal over an opaque back face"; equal mode tolerance ±0x200 (Z) or ±0xFF (W).
- If the top fails and it is an edge pixel, test and write the **lower** layer.
- Vertex colour is the 9-bit `FinalColor` interpolated, then `>>3`. `s,t` are interpolated and truncated to s16.
- Texture: enabled by `DISP3DCNT` bit 0 and format ≠ 0; `s,t >>= 4`; repeat/flip/clamp per axis. Palette base `<<4` (format 2: `<<3`). Texel and toon channels expand `c ? 2c+1 : 0`. Alpha: format 1 (A3I5) `((p>>3)&0x1C) + (p>>6)`, 6 (A5I3) `p>>3`, 7 (direct) bit 15 ? 31 : 0; in formats 2-4 index 0 has alpha 0 if `TexParam` bit 29, else 31. Palette reads are masked `0x1FFFF`, texels `0x7FFFF`.
- Format 5 (4×4 compressed): `a = (base + (t&0x3FC)*(w>>2) + (s&0x3FC) + (t&3)) & 0x7FFFF`; texel `v = (byte[a] >> 2(s&3)) & 3`, the byte read as 0 if `a` is in `0x20000-0x3FFFF`; `info` = u16 at `0x20000 + ((a & 0x1FFFC)>>1)`, plus `0x10000` if `a >= 0x40000`; `off = (info & 0x3FFF)<<2`, `mode = info>>14`, colours `c0, c1, …` at palette byte offsets `off, off+2, …`. `v` 0: c0. `v` 1: c1. `v` 2: mode 1 `(c0+c1)>>1` per 5-bit channel, mode 3 `(5c0+3c1)>>3`, else c2. `v` 3: mode 2 c3, mode 3 `(3c0+5c1)>>3`, else transparent (colour 0, alpha 0). Alpha is 31 otherwise.
- Combine: modulate `((t+1)(v+1)-1)>>6`, alpha `((ta+1)(pa+1)-1)>>5`; decal: texture alpha 0 gives the vertex colour and 31 the texel **exactly**, else `(t*ta + v*(31-ta))>>5`, alpha = polygon alpha; toon replaces vertex colour by table entry `vr>>1`; highlight first sets green and blue to red, combines, then adds toon entry `vr>>1` (clamped 63); wireframe alpha 31.
- Alpha test: discard if `alpha <= RenderAlphaRef`.
- Opaque (alpha 31): write colour, depth, attr; on edge pixels with AA store coverage and push the old pixel to the lower layer.
- Translucent: attr becomes `(polyattr & 0xE0F0) | ((polyattr>>8) & 0xFF0000) | bit 22 | (dst & 0xFF001F0F)` (the destination keeps its edge flags, coverage and opaque id); rejected if the pixel already holds translucent ID equal to this one; depth written only if attr bit 11; blend `(a+1)` / `32-(a+1)` `>>5` if `DISP3DCNT` bit 3, alpha = max; a destination alpha of 0 takes the source; also applied to the lower layer under edges. Fog bit is ANDed.
- Attribute word: bits 0-3 edge flags, 4 back-facing, 8-12 coverage, 15 fog, 16-21 translucent id, 22 translucent, 24-29 polygon id.

#### E.3.6 Shadows (`GPU3D_Soft.cpp:711-937`)
- A mask line clears its stencil row (`y&1`) when the previous polygon on the path was not a mask; a normal polygon resets that flag.
- Mask **assigns** stencil 1 where the depth test against the top **fails**, and ORs 2 where the lower layer fails (tested only if the top has edge flags); it writes no colour.
- Alpha test is done early and **returns before `SlopeL/R.Step()`**.
- Shadow polygons draw only where stencil ≠ 0. Without stencil bit 0 they test and write the lower layer; without bit 1 they ignore the destination's edge flags. The destination attr used is the top one, read before that redirect.
- ID test for a translucent shadow: over a translucent pixel compare translucent IDs, over an opaque pixel compare with its **opaque** polygon ID; equal = skip.
- Stencil rows and `PrevIsShadowMask` are not cleared per frame: they carry into the next rendered frame.

#### E.3.7 Final pass (`:1414-1621`)
1. Edge marking (bit 5): pixels with edge flags whose neighbour (4-way) has a different polygon id and greater depth take `EdgeTable[id>>3]`; coverage set to 16.
2. Fog (bit 7): if depth < offset use table entry 0; else `((z-offset)>>2) << shift` in **u32** (can wrap), index `>>17` capped at 32, linear between neighbours in the 34-entry table, a result ≥127 → 128. Bit 6 = alpha only. Applies to the top pixel if its attr bit 15 is set, and to the lower one if the top has edge flags **and** the lower attr has bit 15. Fog colour expands `c ? 2c+1 : 0`, its alpha is bits 16-20; `out = (fog*density + src*(128-density)) >> 7`.
3. Anti-aliasing (bit 4): for edge pixels, coverage 31 keep; 0 take the lower pixel; else mix by `coverage+1` / `31-coverage` `>>5` (colour only if the lower alpha > 0; alpha always).

### E.4 Differences from hardware to keep
`GPU3D_Soft.h:181, 285` (interpolation and slope imprecision), `GPU3D_Soft.cpp:559, 787, 815, 839, 995-999, 1089, 1428-1444, 1486, 1503, 1811`.

### E.5 Hot path and speed
Per pixel: interpolation, depth test, texture fetch, blend. Per line: edge walking over the whole list.
- Parallelise by horizontal bands **only** if order within each line is kept and shadow stencil state (which carries across lines of consecutive mask polygons, `y&1` rows) and edge stepping are reproduced.
- Decode textures to a cache keyed on the flat snapshot; SIMD spans for opaque, non-AA pixels.
- Frame reuse already exists (`FrameIdentical`).

### E.7 Tests
Triangle per texture format; two overlapping translucent quads with equal and different IDs; shadow mask with alpha 0 reference; swapped (bow-tie) quad; AA on a 1-line polygon; fog with shift 10+. Compare `fb_*` and, through capture, `vram`.

---

## F. What may be skipped, cached or deferred

### F.1 State that depends on pixels being drawn

| State | Depends on | Cheap substitute without drawing |
|---|---|---|
| `Win0Active`/`Win1Active` bit 1 (saved) | `CalculateWindowMask` running | When the line would have composed (unit on, not forced blank, `VCount<192`, `line<192`) and `DISPCNT` bit 13/14 set: bit 1 = `X1 > X2`. |
| VRAM bytes (saved) | display capture | none: compose the engine A line and/or the 3D line whenever `CaptureEnable` and `VCount` is inside the capture height |
| Flat copies (not saved, but A.3.3 makes their history visible) | every `DeriveState` call | keep the calls (F.2 item 3) |
| Stencil rows, `PrevIsShadowMask` (not saved) | rendering 3D frames | see F.2 item 5 |
| Colour, depth and attribute buffers (not saved) | rendering 3D frames | see F.2 items 4 and 6 |
| Sprite collisions, line overflow, sprite time limit | — | do not exist |
| `DISPSTAT`, `VCOUNT`, IRQs, DMA triggers, FIFO pointers, `CaptureCnt`, `GXSTAT`, geometry RAM | nothing drawn | keep as is |
| 3D registers readable by the CPU | nothing from the rasteriser | `0x320` is a constant |

The only CPU-readable path for rendered pixels is capture.

### F.2 Headless (needs only memory)
Skip every 2D and 3D pixel operation except what a capture reads: engine B is never composed, engine A and the 3D image only on lines with `CaptureEnable` and `VCount` inside the capture height, and the output stage (B: display modes, brightness, framebuffer) never. Conditions:
1. The `Win?Active` substitute above, for both engines.
2. On capture lines, everything that feeds the captured pixels is produced exactly: sprites, 2D A and 3D. Sprites are drawn one line early, so draw engine A's sprites while `CaptureEnable` is set (the `DrawSprites` argument is the scheduler line and the capture uses `VCount`, so filtering by the capture height is only safe while nothing writes `VCOUNT`). Line 0's are drawn at `VCount` 262 HBlank, before `CaptureEnable` is set and while `DISPCAPCNT` bit 31 can still be written, so **always** draw them (or snapshot their inputs). `DrawSprites` does nothing on a powered-off engine: the buffers then keep the last real draw, so keep its inputs if you skipped it.
3. Keep every `DeriveState` + copy where the reference has it (BG and ext palettes in every line the reference would compose, OBJ in each `DrawSprites`, textures at line 215), for both engines, whether or not pixels follow (A.3.3). The calls are cheap next to the drawing.
4. The 3D image a capture reads was rendered at line 215 of the **previous** frame, before capture may have been requested. Keep the render inputs (latched registers, list, flats) and render on the first `GetLine` that needs it, which must come before the next `VBlank` or 3D power-off replaces them. A frame marked `FrameIdentical` has the same inputs, so it can be rendered late the same way; keep an "image not rendered" mark and never reuse a buffer that carries it.
5. Stencil rows and `PrevIsShadowMask` carry from one rendered frame into the next (E.3.6). If the list holds a shadow-mask polygon, render it at line 215 even when nothing reads it, and only once: a second pass starts from the bottom layer the first one left, which a mask reads. A skipped frame that would have drawn only other polygons would have left `PrevIsShadowMask` false, so clear it then.
6. Bottom-layer contents also persist. Within a drawn frame stale ones never reach the picture (E.3.2). After skipped frames that held polygons they can: a shadow mask drawn without antialiasing reads a bottom layer that nothing has renewed, and a later antialiased shadow reads the stencil value that test set. From such a mask on the pictures may differ from the reference's, so a run that asks for one of them must stop and say so.

Items 1-4 were checked on 123 savestates and a direct boot (60 frames each, 15 of them for 300) by comparing RAM, VRAM, palette, OAM, IO, CPU and savestate hashes per frame against the untouched core, including runs with captures forced through `DISPCAPCNT` (all sizes, offsets, sources and modes). No run held a shadow polygon; items 5 and 6 are checked with constructed frames (`tools/render3d-vectors`).

On the reference core the skip removes 22-25 million user instructions per frame in scenes with 3D (45-50%), 27 million on a 2D menu (40%) and 14 million during boot (23%), with captures off.

### F.3 Pixels every frame: skip or reuse
- **Line reuse:** the line equals last frame's if every input in table 1.3 is unchanged, including palette, OAM, flat bytes, the 3D line and counters. State side effects are then the `Win?Active` substitute and the `DeriveState` calls (A.3.3).
- **Frame reuse:** if no line's inputs changed, keep the framebuffer. Remember the two-buffer swap: the back buffer holds the frame before last.
- **Deferred drawing:** a line may be drawn later (even on another thread) if the drawer gets a snapshot of registers, window state, mosaic/affine counters, palette, OAM, `OBJLine` and VRAM, or if every write to them forces the pending lines first. `DrawScanline` must still happen before the capture-visible moment when the captured bank is read by the CPU.
- **3D:** may be rendered at any time between line 215 and the first `GetLine` of the next frame from the latched registers, list and the snapshot flats. Unthreaded reference behaviour = render at 215.

---

## G. Size, file split and order

| Source | Lines | Port notes |
|---|---|---|
| `GPU.cpp/h` | 1743 + 880 | drop capture-block code and renderer plumbing |
| `GPU_Soft.cpp/h`, `GPU_ColorOp.h` | 455 + 74 + 82 | |
| `GPU2D.cpp/h` | 761 + 141 | |
| `GPU2D_Soft.cpp/h` | 1547 + 102 | |
| `GPU3D.cpp/h` | 2921 + 350 | |
| `GPU3D_Soft.cpp/h` | 1852 + 514 | |
| `NonStupidBitfield.h` | 301 | only `SetRange`, iterate, clear |

Suggested files: `lcd` (timing, events, DISPSTAT), `vram_map`, `vram_access`, `vram_track`, `output` (B), `ppu_regs`, `ppu_bg`, `ppu_obj`, `ppu_compose`, `gx_fifo`, `gx_cycles`, `gx_matrix`, `gx_vertex`, `gx_polygon`, `gx_test_regs`, `rast_setup`, `rast_span`, `rast_texture`, `rast_post`, `savestate_gpu`.

Order, with the comparer column that proves each step (columns are those of the lockstep comparer in `tools/judge`):

| Step | Build | Columns |
|---|---|---|
| 1 | LCD timing, `DISPSTAT/VCOUNT`, IRQs, DMA triggers | `sys_ts`, `arm9_ts`, `arm7_ts`, `io`, `events` |
| 2 | VRAM mapping and CPU access, palette, OAM | `vram`, `palette`, `oam`, `io` |
| 3 | 2D registers and per-line counters | `io`, then `state` (`GP2A/B`) |
| 4 | 2D compose and output stage | `fb_top`, `fb_bottom` |
| 5 | Capture and display FIFO | `vram`, `mainram`, `fb_*` |
| 6 | FIFO, cycle model, `GXSTAT`, IRQ/DMA/stall | `arm9_ts`, `events`, `io`, `mainram` |
| 7 | Matrices, lighting, vertices, polygons, sort | `state` (`GP3D`) |
| 8 | Rasteriser | `fb_*`, `vram` via capture |
| 9 | Savestate load/save | `state`, and the first frame after a load |

`io` does not include `GXSTAT` or the other 3D status registers; use `state` for those. `state` needs byte-identical melonDS savestates, so steps 1-3 can only use it once the other sections also match.
