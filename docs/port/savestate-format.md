# Savestate format 14.0

The byte layout melonDS 94f9bf5 writes and reads for a DS (not a DSi), and what a load does
beyond copying those bytes. Source references are `file:line` under `src/`. Statements marked
*inferred* come from reading code and have not been run.

## Container

All integers are little-endian. Nothing is compressed, checksummed or aligned.

File header, 16 bytes:

| Offset | Size | Contents |
|---|---|---|
| 0x0 | 4 | magic `4D 45 4C 4E` (`MELN`) |
| 0x4 | 2 | major version, 14 |
| 0x6 | 2 | minor version, 0 |
| 0x8 | 4 | total file length in bytes, header included |
| 0xC | 4 | reserved, written 0, ignored on load |

Each section is a 16-byte header followed by its body:

| Offset | Size | Contents |
|---|---|---|
| 0x0 | 4 | tag, four ASCII characters |
| 0x4 | 4 | section length in bytes, **this header included** |
| 0x8 | 8 | reserved, written 0, ignored on load |

The next section starts at `this header + length`. On load, each section is found by walking
from file offset 0x10 and comparing tags (`Savestate.cpp:360-398`), so melonDS accepts any
order; the first matching tag wins and unknown tags are skipped. The length is used only for
that walk. Fields are then read sequentially, with no check that they end where the section
ends. melonDS always writes the order below.

Primitive types used in the tables:

| Type | Bytes | Load rule |
|---|---|---|
| u8, u16, u32, u64, s16, s32 | 1-8 | copied |
| bool8 | 1 | any nonzero value is true (`Savestate.cpp:194-207`) |
| bool32 | 4 | any nonzero value is true (`Savestate.cpp:209-223`) |

A **FIFO** is `NumOccupied u32`, `ReadPos u32`, `WritePos u32`, then every slot of the ring,
used or not (`FIFO.h:41-48`). Reading an empty FIFO returns the last entry taken (`FIFO.h:64-67`),
so stale slots are state.

A 3D command entry (`GXENTRY`) is 8 bytes: `Param u32`, `Command u8`, 3 padding bytes. melonDS
never initialises the padding.

## Compression

melonDS reads and writes savestates raw (`frontend/qt_sdl/EmuInstance.cpp:715-811`). There is no
gzip or zstd step. Tools that store states gzipped inflate them before handing them to the core.
A loader may recognise the gzip magic `1F 8B`; melonDS does not.

## Sections

Offsets are for a retail cartridge with L = 64 KiB of save memory and an empty slot 2. Sections
after `NDCS` move by the difference in L.

| Section | Body offset in the file | Section length (header included) |
|---|---|---|
| `NDSG` | 0x0000020 | 16876367 |
| `DMA0` | 0x101836F | 336 |
| `DMA1` | 0x10184BF | 336 |
| `DMA2` | 0x101860F | 336 |
| `DMA3` | 0x101875F | 336 |
| `DMA4` | 0x10188AF | 336 |
| `DMA5` | 0x10189FF | 336 |
| `DMA6` | 0x1018B4F | 336 |
| `DMA7` | 0x1018C9F | 336 |
| `ARM9` | 0x1018DEF | 188 |
| `CP15` | 0x1018EAB | 49232 |
| `ARM7` | 0x1024EFB | 188 |
| `NDSC` | 0x1024FB7 | 166 |
| `NDCS` | 0x102505D | 65597 |
| `GBAC` | 0x103509A | 24 |
| `GPUG` | 0x10350B2 | 676794 |
| `GP2A` | 0x10DA46C | 161 |
| `GP2B` | 0x10DA50D | 161 |
| `GP3D` | 0x10DA5AE | 1572864 |
| `SPU.` | 0x125A5AE | 1815 |
| `MIC.` | 0x125ACC5 | 36 |
| `SPIG` | 0x125ACE9 | 18 |
| `SPPW` | 0x125ACFB | 42 |
| `SPFW` | 0x125AD25 | 31 |
| `SPTS` | 0x125AD44 | 24 |
| `RTC.` | 0x125AD5C | 84 |
| `WIFI` | 0x125ADB0 | 38893 |
| end | 0x126458D | total 19285389 |

`DMA0`-`DMA3` are ARM9 channels 0-3, `DMA4`-`DMA7` ARM7 channels 0-3. `GP2A` and `GP2B` are the
two 2D engines. Tags with a dot (`SPU.`, `MIC.`, `RTC.`) include the dot.

## Fields

Offsets below are relative to the section body (16 bytes after the tag).

### NDSG: memory, system registers, scheduler

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32 | 4 | config | console flags; bit 0 = DSi, so 0 for a DS |
| 0x4 | u8[16777216] | 16777216 | MainRAM | 16 MiB buffer; a DS uses the first 4 MiB, the rest stays zero |
| 0x1000004 | u8[32768] | 32768 | SharedWRAM |  |
| 0x1008004 | u8[65536] | 65536 | ARM7WRAM |  |
| 0x1018004 | u16[2] | 4 | ExMemCnt | [0] ARM9 EXMEMCNT, [1] ARM7 EXMEMSTAT |
| 0x1018008 | u16 | 2 | WifiWaitCnt | WIFIWAITCNT |
| 0x101800A | u32[2] | 8 | IME | [0] ARM9, [1] ARM7 |
| 0x1018012 | u32[2] | 8 | IE | same order |
| 0x101801A | u32[2] | 8 | IF | same order |
| 0x1018022 | u32 | 4 | IE2 | DSi register, still saved |
| 0x1018026 | u32 | 4 | IF2 | DSi register, still saved |
| 0x101802A | u8 | 1 | PostFlag9 |  |
| 0x101802B | u8 | 1 | PostFlag7 |  |
| 0x101802C | u16 | 2 | PowerControl9 | POWCNT1 |
| 0x101802E | u16 | 2 | PowerControl7 | POWCNT2 |
| 0x1018030 | u16 | 2 | ARM7BIOSProt |  |
| 0x1018032 | u16 | 2 | IPCSync9 |  |
| 0x1018034 | u16 | 2 | IPCSync7 |  |
| 0x1018036 | u16 | 2 | IPCFIFOCnt9 |  |
| 0x1018038 | u16 | 2 | IPCFIFOCnt7 |  |
| 0x101803A | u32 | 4 | IPCFIFO9.NumOccupied |  |
| 0x101803E | u32 | 4 | IPCFIFO9.ReadPos |  |
| 0x1018042 | u32 | 4 | IPCFIFO9.WritePos |  |
| 0x1018046 | u32[16] | 64 | IPCFIFO9.Entries | all 16 slots, including stale ones |
| 0x1018086 | u32 | 4 | IPCFIFO7.NumOccupied |  |
| 0x101808A | u32 | 4 | IPCFIFO7.ReadPos |  |
| 0x101808E | u32 | 4 | IPCFIFO7.WritePos |  |
| 0x1018092 | u32[16] | 64 | IPCFIFO7.Entries |  |
| 0x10180D2 | u16 | 2 | DivCnt | control register only; operands and results are not saved |
| 0x10180D4 | u16 | 2 | SqrtCnt | same |
| 0x10180D6 | u32 | 4 | CPUStop | bit mask of CPUs stopped by DMA and similar |
| 0x10180DA | element x 8 | 8 x 12 = 96 | Timers | 0-3 ARM9, 4-7 ARM7 |
| 0x101813A | u8[2] | 2 | TimerCheckMask | per CPU |
| 0x101813C | u64[2] | 16 | TimerTimestamp | per CPU |
| 0x101814C | u32[4] | 16 | DMA9Fill | DMA0FILL-DMA3FILL |
| 0x101815C | element x 25 | 25 x 16 = 400 | SchedList | index = event id (table below); inactive slots hold old values |
| 0x10182EC | u32 | 4 | SchedListMask | bit n set = event n is scheduled |
| 0x10182F0 | u64 | 8 | ARM9Timestamp |  |
| 0x10182F8 | u64 | 8 | ARM9Target |  |
| 0x1018300 | u64 | 8 | ARM7Timestamp |  |
| 0x1018308 | u64 | 8 | ARM7Target |  |
| 0x1018310 | u64 | 8 | SysTimestamp |  |
| 0x1018318 | u64 | 8 | LastSysClockCycles |  |
| 0x1018320 | u64 | 8 | FrameStartTimestamp |  |
| 0x1018328 | u32 | 4 | NumFrames |  |
| 0x101832C | u32 | 4 | NumLagFrames |  |
| 0x1018330 | bool32 | 4 | LagFrameFlag |  |
| 0x1018334 | u16[2] | 4 | KeyCnt | [0] ARM9, [1] ARM7; the key state itself is not saved |
| 0x1018338 | u16 | 2 | RCnt | RCNT |
| 0x101833A | u8 | 1 | WRAMCnt | read, but **not applied** on load (see "A load leaves stale") |
| 0x101833B | bool32 | 4 | RunningGame |  |

Element of `Timers` (12 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u16 | 2 | Reload |  |
| 0x2 | u16 | 2 | Cnt |  |
| 0x4 | u32 | 4 | Counter |  |
| 0x8 | u32 | 4 | CycleShift |  |

Element of `SchedList` (16 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u64 | 8 | Timestamp |  |
| 0x8 | u32 | 4 | FuncID |  |
| 0xC | u32 | 4 | Param |  |

Event ids (`NDS.h:55-85`): 0 LCD, 1 SPU, 2 Wi-Fi, 3 RTC, 4 display FIFO, 5 cartridge ROM
transfer (ARM9), 6 cartridge SPI transfer (ARM9), 7 cartridge ROM (ARM7), 8 cartridge SPI (ARM7),
9 SPI transfer, 10 divide, 11 square root, 12-24 DSi only.

`FuncID` indexes a table of at most 3 handlers registered by the owning device; `Param` is passed
to it.

### DMA0-DMA7 (each)

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32 | 4 | SrcAddr |  |
| 0x4 | u32 | 4 | DstAddr |  |
| 0x8 | u32 | 4 | Cnt |  |
| 0xC | u32 | 4 | StartMode |  |
| 0x10 | u32 | 4 | CurSrcAddr |  |
| 0x14 | u32 | 4 | CurDstAddr |  |
| 0x18 | u32 | 4 | RemCount |  |
| 0x1C | u32 | 4 | IterCount |  |
| 0x20 | s32 | 4 | SrcAddrInc | signed step |
| 0x24 | s32 | 4 | DstAddrInc | signed step |
| 0x28 | u32 | 4 | Running | 0 idle; nonzero = transfer pending or running |
| 0x2C | bool32 | 4 | InProgress |  |
| 0x30 | bool32 | 4 | IsGXFIFODMA |  |
| 0x34 | u32 | 4 | MRAMBurstCount |  |
| 0x38 | bool32 | 4 | Executing |  |
| 0x3C | bool32 | 4 | Stall |  |
| 0x40 | u8[256] | 256 | MRAMBurstTable | copy of the main RAM burst timing table in use |

### ARM9 and ARM7 (same layout)

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | s32 | 4 | Cycles |  |
| 0x4 | u32 | 4 | Halted | halt state |
| 0x8 | u32[16] | 64 | R | r0-r15 |
| 0x48 | u32 | 4 | CPSR |  |
| 0x4C | u32[8] | 32 | R_FIQ | r8-r14 of FIQ mode, then SPSR_fiq |
| 0x6C | u32[3] | 12 | R_SVC | r13, r14, SPSR |
| 0x78 | u32[3] | 12 | R_ABT | r13, r14, SPSR |
| 0x84 | u32[3] | 12 | R_IRQ | r13, r14, SPSR |
| 0x90 | u32[3] | 12 | R_UND | r13, r14, SPSR |
| 0x9C | u32 | 4 | CurInstr | prefetch |
| 0xA0 | u32[2] | 8 | NextInstr | prefetch |
| 0xA8 | u32 | 4 | ExceptionBase |  |

The banks are stored as the core keeps them: a mode change swaps `R` with the bank, so the bank of
the mode in `CPSR` holds the user-mode r13/r14 (r8-r14 for FIQ), not that mode's own values
(`ARM.cpp:448-525`). The SPSR word is not swapped.

`ARM7` follows `CP15` in the file; `CP15` is the second half of the ARM9's save routine
(`ARM.cpp:272-276`).

### CP15

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32 | 4 | CP15Control | control register |
| 0x4 | u32 | 4 | DTCMSetting |  |
| 0x8 | u32 | 4 | ITCMSetting |  |
| 0xC | u8[32768] | 32768 | ITCM |  |
| 0x800C | u8[16384] | 16384 | DTCM |  |
| 0xC00C | u32 | 4 | PU_CodeCacheable |  |
| 0xC010 | u32 | 4 | PU_DataCacheable |  |
| 0xC014 | u32 | 4 | PU_DataCacheWrite |  |
| 0xC018 | u32 | 4 | PU_CodeRW |  |
| 0xC01C | u32 | 4 | PU_DataRW |  |
| 0xC020 | u32[8] | 32 | PU_Region | protection region registers 0-7 |

### NDSC: cartridge slot

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u8 | 1 | LogicalNum |  |
| 0x1 | u64 | 8 | Key2_X |  |
| 0x9 | u64 | 8 | Key2_Y |  |
| 0x11 | u8 | 1 | CPUSelect | 0 = ARM9 owns the slot, 1 = ARM7 |
| 0x12 | u8 | 1 | PowerState |  |
| 0x13 | bool8 | 1 | CartActive |  |
| 0x14 | element x 2 | 2 x 61 = 122 | Interfaces | [0] ARM9 registers, [1] ARM7 registers |
| 0x8E | u32 | 4 | CartType | 0 if no cartridge |
| 0x92 | u32 | 4 | CartChecksum | 0 if no cartridge |

Element of `Interfaces` (61 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u16 | 2 | SPICnt |  |
| 0x2 | u8 | 1 | SPIData |  |
| 0x3 | u32 | 4 | ROMCnt |  |
| 0x7 | u8[8] | 8 | ROMCommand |  |
| 0xF | u64 | 8 | Key2_Seed0 |  |
| 0x17 | u64 | 8 | Key2_Seed1 |  |
| 0x1F | u32 | 4 | ROMTransferPos |  |
| 0x23 | u32 | 4 | ROMTransferLen |  |
| 0x27 | u32[2] | 8 | ROMData |  |
| 0x2F | u32 | 4 | ROMDataPosCPU |  |
| 0x33 | u32 | 4 | ROMDataPosCart |  |
| 0x37 | u32 | 4 | ROMDataCount |  |
| 0x3B | bool8 | 1 | ROMDataLate |  |
| 0x3C | bool8 | 1 | SPISelected |  |

`CartType` values (`NDSCart/CartCommon.h:36-45`): 0x001 generic, 0x101 retail, 0x102 retail with
NAND, 0x103 retail with infrared, 0x104 retail with Bluetooth, 0x201 homebrew, 0x301 unlicensed
R4. `CartChecksum` is CRC32 over the first 0x40 header bytes, then the ARM9 binary, then the ARM7
binary, as they sit in the emulator's copy of the ROM (`NDSCart/CartCommon.cpp:61-76`). For a
dump with a decrypted secure area, melonDS re-encrypts that area at insertion with a key table
taken from the ARM7 BIOS (`NDSCart.cpp:525-552`), so **the checksum depends on which BIOS is
loaded**.

### NDCS: cartridge internal state (present only with a cartridge)

Retail cartridge, L = 0x10000:

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | bool8 | 1 | ResetState |  |
| 0x1 | u32 | 4 | CmdEncMode | 0 raw, 1 KEY1, 2 KEY2 |
| 0x5 | u32 | 4 | DataEncMode | same scale |
| 0x9 | bool8 | 1 | DSiMode |  |
| 0xA | u8[8] | 8 | ROMCmd | last 8-byte command |
| 0x12 | u32 | 4 | ROMAddr |  |
| 0x16 | bool8 | 1 | SPISelected |  |
| 0x17 | u32 | 4 | SRAMLength | save memory size L; shown here for L = 0x10000 |
| 0x1B | u8[65536] | 65536 | SRAM | save memory contents, L bytes |
| 0x1001B | u32 | 4 | SRAMPos |  |
| 0x1001F | u8 | 1 | SRAMCmd |  |
| 0x10020 | u32 | 4 | SRAMAddr |  |
| 0x10024 | u8 | 1 | SRAMStatus |  |
| 0x10025 | u32 | 4 | SRAMSaveAddr |  |
| 0x10029 | u32 | 4 | SRAMSaveLen |  |

The first seven rows are common to every cartridge type; the rest depends on `CartType`:

| Type | Body after the common 0x17 bytes |
|---|---|
| generic, homebrew | nothing |
| retail, retail Bluetooth | `SRAMLength u32`, `SRAM[L]`, `SRAMPos u32`, `SRAMCmd u8`, `SRAMAddr u32`, `SRAMStatus u8`, `SRAMSaveAddr u32`, `SRAMSaveLen u32` |
| retail infrared | retail, then `IRCmd u8` (`NDSCart/CartRetailIR.cpp:64-69`) |
| retail NAND | retail, then `SRAMBase u32`, `SRAMWindow u32`, `SRAMWriteBuffer[0x800]`, `SRAMWritePos u32`, `SRAMWriteLen u32` (`NDSCart/CartRetailNAND.cpp:62-75`) |
| unlicensed R4 | `FATEntryOffset[2] u32`, `Buffer[512]` (`NDSCart/CartR4.cpp:101-108`) |

### GBAC: slot 2

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32 | 4 | CartType | 0 for an empty slot 2 |
| 0x4 | u32 | 4 | CartChecksum | 0 for an empty slot 2 |

With a slot-2 cartridge inserted and matching, its own data follows in a `GBCS` section
(`GBACart.cpp:806-838`), which is outside the scope here.

### GPUG: video memory and LCD state

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | bool8 | 1 | ScreensEnabled |  |
| 0x1 | bool8 | 1 | ScreenSwap | file value is overwritten after load from POWCNT1 |
| 0x2 | u16 | 2 | VCount |  |
| 0x4 | bool8 | 1 | VCountOverride |  |
| 0x5 | u16 | 2 | NextVCount |  |
| 0x7 | u16 | 2 | TotalScanlines |  |
| 0x9 | u16[2] | 4 | DispStat | [0] ARM9, [1] ARM7 |
| 0xD | u16[2] | 4 | VMatch | same order |
| 0x11 | u16[16] | 32 | DispFIFO |  |
| 0x31 | u8 | 1 | DispFIFOReadPtr |  |
| 0x32 | u8 | 1 | DispFIFOWritePtr |  |
| 0x33 | u16[256] | 512 | DispFIFOBuffer |  |
| 0x233 | u16 | 2 | MasterBrightnessA |  |
| 0x235 | u16 | 2 | MasterBrightnessB |  |
| 0x237 | u32 | 4 | CaptureCnt |  |
| 0x23B | bool8 | 1 | CaptureEnable |  |
| 0x23C | u8[2048] | 2048 | Palette |  |
| 0xA3C | u8[2048] | 2048 | OAM |  |
| 0x123C | u8[131072] | 131072 | VRAM_A |  |
| 0x2123C | u8[131072] | 131072 | VRAM_B |  |
| 0x4123C | u8[131072] | 131072 | VRAM_C |  |
| 0x6123C | u8[131072] | 131072 | VRAM_D |  |
| 0x8123C | u8[65536] | 65536 | VRAM_E |  |
| 0x9123C | u8[16384] | 16384 | VRAM_F |  |
| 0x9523C | u8[16384] | 16384 | VRAM_G |  |
| 0x9923C | u8[32768] | 32768 | VRAM_H |  |
| 0xA123C | u8[16384] | 16384 | VRAM_I |  |
| 0xA523C | u8[9] | 9 | VRAMCNT | banks A-I |
| 0xA5245 | u8 | 1 | VRAMSTAT |  |
| 0xA5246 | u32 | 4 | VRAMMap_LCDC | bit n = bank n is mapped here; same meaning in all VRAMMap_* fields |
| 0xA524A | u32[32] | 128 | VRAMMap_ABG |  |
| 0xA52CA | u32[16] | 64 | VRAMMap_AOBJ |  |
| 0xA530A | u32[8] | 32 | VRAMMap_BBG |  |
| 0xA532A | u32[8] | 32 | VRAMMap_BOBJ |  |
| 0xA534A | u32[4] | 16 | VRAMMap_ABGExtPal |  |
| 0xA535A | u32 | 4 | VRAMMap_AOBJExtPal |  |
| 0xA535E | u32[4] | 16 | VRAMMap_BBGExtPal |  |
| 0xA536E | u32 | 4 | VRAMMap_BOBJExtPal |  |
| 0xA5372 | u32[4] | 16 | VRAMMap_Texture |  |
| 0xA5382 | u32[8] | 32 | VRAMMap_TexPal |  |
| 0xA53A2 | u32[2] | 8 | VRAMMap_ARM7 |  |

### GP2A and GP2B: 2D engines (same layout)

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32 | 4 | DispCnt |  |
| 0x4 | u32[3] | 12 | DispCntLatch |  |
| 0x10 | u8 | 1 | LayerEnable |  |
| 0x11 | u8 | 1 | OBJEnable |  |
| 0x12 | u8 | 1 | ForcedBlank |  |
| 0x13 | u16[4] | 8 | BGCnt |  |
| 0x1B | u16[4] | 8 | BGXPos |  |
| 0x23 | u16[4] | 8 | BGYPos |  |
| 0x2B | s32[2] | 8 | BGXRef |  |
| 0x33 | s32[2] | 8 | BGYRef |  |
| 0x3B | s32[2] | 8 | BGXRefInternal |  |
| 0x43 | s32[2] | 8 | BGYRefInternal |  |
| 0x4B | s32[2] | 8 | BGXRefReload |  |
| 0x53 | s32[2] | 8 | BGYRefReload |  |
| 0x5B | s16[2] | 4 | BGRotA |  |
| 0x5F | s16[2] | 4 | BGRotB |  |
| 0x63 | s16[2] | 4 | BGRotC |  |
| 0x67 | s16[2] | 4 | BGRotD |  |
| 0x6B | u8[4] | 4 | Win0Coords |  |
| 0x6F | u8[4] | 4 | Win1Coords |  |
| 0x73 | u8[4] | 4 | WinCnt |  |
| 0x77 | u8[2] | 2 | BGMosaicSize |  |
| 0x79 | u8[2] | 2 | OBJMosaicSize |  |
| 0x7B | u8 | 1 | BGMosaicY |  |
| 0x7C | u8 | 1 | BGMosaicYMax |  |
| 0x7D | u8 | 1 | OBJMosaicY |  |
| 0x7E | bool8 | 1 | BGMosaicLatch |  |
| 0x7F | bool8 | 1 | OBJMosaicLatch |  |
| 0x80 | u32 | 4 | BGMosaicLine |  |
| 0x84 | u32 | 4 | OBJMosaicLine |  |
| 0x88 | u16 | 2 | BlendCnt |  |
| 0x8A | u16 | 2 | BlendAlpha | not set by the 2D reset, so arbitrary if BLDALPHA was never written |
| 0x8C | u8 | 1 | EVA |  |
| 0x8D | u8 | 1 | EVB |  |
| 0x8E | u8 | 1 | EVY |  |
| 0x8F | u8 | 1 | Win0Active |  |
| 0x90 | u8 | 1 | Win1Active |  |

### GP3D: 3D engine

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32 | 4 | CmdFIFO.NumOccupied |  |
| 0x4 | u32 | 4 | CmdFIFO.ReadPos |  |
| 0x8 | u32 | 4 | CmdFIFO.WritePos |  |
| 0xC | element x 256 | 256 x 8 = 2048 | CmdFIFO.Entries | `pad` is uninitialised in melonDS |
| 0x80C | u32 | 4 | CmdPIPE.NumOccupied |  |
| 0x810 | u32 | 4 | CmdPIPE.ReadPos |  |
| 0x814 | u32 | 4 | CmdPIPE.WritePos |  |
| 0x818 | element x 4 | 4 x 8 = 32 | CmdPIPE.Entries |  |
| 0x838 | u32 | 4 | NumCommands |  |
| 0x83C | u32 | 4 | CurCommand |  |
| 0x840 | u32 | 4 | ParamCount |  |
| 0x844 | u32 | 4 | TotalParams |  |
| 0x848 | u32 | 4 | NumPushPopCommands |  |
| 0x84C | u32 | 4 | NumTestCommands |  |
| 0x850 | u32 | 4 | DispCnt |  |
| 0x854 | u8 | 1 | AlphaRefVal |  |
| 0x855 | u8 | 1 | AlphaRef |  |
| 0x856 | u16[32] | 64 | ToonTable |  |
| 0x896 | u16[8] | 16 | EdgeTable |  |
| 0x8A6 | u32 | 4 | FogColor |  |
| 0x8AA | u32 | 4 | FogOffset |  |
| 0x8AE | u8[32] | 32 | FogDensityTable |  |
| 0x8CE | u32 | 4 | ClearAttr1 |  |
| 0x8D2 | u32 | 4 | ClearAttr2 |  |
| 0x8D6 | u32 | 4 | RenderDispCnt |  |
| 0x8DA | u8 | 1 | RenderAlphaRef |  |
| 0x8DB | u16[32] | 64 | RenderToonTable |  |
| 0x91B | u16[8] | 16 | RenderEdgeTable |  |
| 0x92B | u32 | 4 | RenderFogColor |  |
| 0x92F | u32 | 4 | RenderFogOffset |  |
| 0x933 | u32 | 4 | RenderFogShift |  |
| 0x937 | u8[34] | 34 | RenderFogDensityTable | 34 bytes, not 32 |
| 0x959 | u32 | 4 | RenderClearAttr1 |  |
| 0x95D | u32 | 4 | RenderClearAttr2 |  |
| 0x961 | u16 | 2 | RenderXPos |  |
| 0x963 | u32 | 4 | ZeroDotWLimit |  |
| 0x967 | u32 | 4 | GXStat |  |
| 0x96B | u32[32] | 128 | ExecParams |  |
| 0x9EB | u32 | 4 | ExecParamCount |  |
| 0x9EF | s32 | 4 | CycleCount |  |
| 0x9F3 | u64 | 8 | Timestamp |  |
| 0x9FB | u32 | 4 | MatrixMode |  |
| 0x9FF | s32[16] | 64 | ProjMatrix |  |
| 0xA3F | s32[16] | 64 | PosMatrix |  |
| 0xA7F | s32[16] | 64 | VecMatrix |  |
| 0xABF | s32[16] | 64 | TexMatrix |  |
| 0xAFF | s32[16] | 64 | ProjMatrixStack |  |
| 0xB3F | s32[512] | 2048 | PosMatrixStack |  |
| 0x133F | s32[512] | 2048 | VecMatrixStack |  |
| 0x1B3F | s32[16] | 64 | TexMatrixStack |  |
| 0x1B7F | s32 | 4 | ProjMatrixStackPointer |  |
| 0x1B83 | s32 | 4 | PosMatrixStackPointer |  |
| 0x1B87 | s32 | 4 | TexMatrixStackPointer |  |
| 0x1B8B | u32[6] | 24 | Viewport |  |
| 0x1BA3 | s32[4] | 16 | PosTestResult |  |
| 0x1BB3 | s16[3] | 6 | VecTestResult |  |
| 0x1BB9 | u32 | 4 | VertexNum |  |
| 0x1BBD | u32 | 4 | VertexNumInPoly |  |
| 0x1BC1 | u32 | 4 | NumConsecutivePolygons |  |
| 0x1BC5 | element x 4 | 4 x 64 = 256 | TempVertexBuffer |  |
| 0x1CC5 | u32 | 4 | LastStripPolygon | polygon index, or 0xFFFFFFFF |
| 0x1CC9 | u32 | 4 | CurRAMBank | half of vertex/polygon RAM being built (0 or 1) |
| 0x1CCD | u32 | 4 | NumVertices |  |
| 0x1CD1 | u32 | 4 | NumPolygons |  |
| 0x1CD5 | u32 | 4 | NumOpaquePolygons |  |
| 0x1CD9 | u32 | 4 | FlushRequest |  |
| 0x1CDD | u32 | 4 | FlushAttributes |  |
| 0x1CE1 | element x 12288 | 12288 x 64 = 786432 | VertexRAM | two banks of 6144 |
| 0xC1CE1 | element x 4096 | 4096 x 188 = 770048 | PolygonRAM | two banks of 2048; `Vertices[j]` is a VertexRAM index or 0xFFFFFFFF |
| 0x17DCE1 | u32 | 4 | CmdStallQueue.NumOccupied |  |
| 0x17DCE5 | u32 | 4 | CmdStallQueue.ReadPos |  |
| 0x17DCE9 | u32 | 4 | CmdStallQueue.WritePos |  |
| 0x17DCED | element x 64 | 64 x 8 = 512 | CmdStallQueue.Entries |  |
| 0x17DEED | s32 | 4 | VertexPipeline |  |
| 0x17DEF1 | s32 | 4 | NormalPipeline |  |
| 0x17DEF5 | s32 | 4 | PolygonPipeline |  |
| 0x17DEF9 | s32 | 4 | VertexSlotCounter |  |
| 0x17DEFD | u32 | 4 | VertexSlotsFree |  |
| 0x17DF01 | u32 | 4 | RenderNumPolygons |  |
| 0x17DF05 | u32[2048] | 8192 | RenderPolygonRAM | PolygonRAM indices, or 0xFFFFFFFF |
| 0x17FF05 | s16[3] | 6 | CurVertex |  |
| 0x17FF0B | u8[3] | 3 | VertexColor |  |
| 0x17FF0E | s16[2] | 4 | TexCoords |  |
| 0x17FF12 | s16[2] | 4 | RawTexCoords |  |
| 0x17FF16 | s16[3] | 6 | Normal |  |
| 0x17FF1C | s16[12] | 24 | LightDirection |  |
| 0x17FF34 | u8[12] | 12 | LightColor |  |
| 0x17FF40 | u8[3] | 3 | MatDiffuse |  |
| 0x17FF43 | u8[3] | 3 | MatAmbient |  |
| 0x17FF46 | u8[3] | 3 | MatSpecular |  |
| 0x17FF49 | u8[3] | 3 | MatEmission |  |
| 0x17FF4C | bool32 | 4 | UseShininessTable |  |
| 0x17FF50 | u8[128] | 128 | ShininessTable |  |
| 0x17FFD0 | bool32 | 4 | AbortFrame |  |
| 0x17FFD4 | bool32 | 4 | GeometryEnabled |  |
| 0x17FFD8 | bool32 | 4 | RenderingEnabled |  |
| 0x17FFDC | u32 | 4 | PolygonMode |  |
| 0x17FFE0 | u32 | 4 | PolygonAttr |  |
| 0x17FFE4 | u32 | 4 | CurPolygonAttr |  |
| 0x17FFE8 | u32 | 4 | TexParam |  |
| 0x17FFEC | u32 | 4 | TexPalette |  |

Element of `CmdFIFO.Entries` (8 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32 | 4 | Param |  |
| 0x4 | u8 | 1 | Command |  |
| 0x5 | u8[3] | 3 | pad |  |

Element of `CmdPIPE.Entries` (8 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32 | 4 | Param |  |
| 0x4 | u8 | 1 | Command |  |
| 0x5 | u8[3] | 3 | pad |  |

Element of `TempVertexBuffer` (64 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | s32[4] | 16 | Position |  |
| 0x10 | s32[3] | 12 | Color |  |
| 0x1C | s16[2] | 4 | TexCoords |  |
| 0x20 | bool32 | 4 | Clipped |  |
| 0x24 | s32[2] | 8 | FinalPosition |  |
| 0x2C | s32[3] | 12 | FinalColor |  |
| 0x38 | s32[2] | 8 | HiresPosition |  |

Element of `VertexRAM` (64 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | s32[4] | 16 | Position |  |
| 0x10 | s32[3] | 12 | Color |  |
| 0x1C | s16[2] | 4 | TexCoords |  |
| 0x20 | bool32 | 4 | Clipped |  |
| 0x24 | s32[2] | 8 | FinalPosition |  |
| 0x2C | s32[3] | 12 | FinalColor |  |
| 0x38 | s32[2] | 8 | HiresPosition |  |

Element of `PolygonRAM` (188 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32[10] | 40 | Vertices |  |
| 0x28 | u32 | 4 | NumVertices |  |
| 0x2C | s32[10] | 40 | FinalZ |  |
| 0x54 | s32[10] | 40 | FinalW |  |
| 0x7C | bool32 | 4 | WBuffer |  |
| 0x80 | u32 | 4 | Attr |  |
| 0x84 | u32 | 4 | TexParam |  |
| 0x88 | u32 | 4 | TexPalette |  |
| 0x8C | bool32 | 4 | FacingView |  |
| 0x90 | bool32 | 4 | Translucent |  |
| 0x94 | bool32 | 4 | IsShadowMask |  |
| 0x98 | bool32 | 4 | IsShadow |  |
| 0x9C | s32 | 4 | Type |  |
| 0xA0 | u32 | 4 | VTop |  |
| 0xA4 | u32 | 4 | VBottom |  |
| 0xA8 | s32 | 4 | YTop |  |
| 0xAC | s32 | 4 | YBottom |  |
| 0xB0 | s32 | 4 | XTop |  |
| 0xB4 | s32 | 4 | XBottom |  |
| 0xB8 | u32 | 4 | SortKey |  |

Element of `CmdStallQueue.Entries` (8 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32 | 4 | Param |  |
| 0x4 | u8 | 1 | Command |  |
| 0x5 | u8[3] | 3 | pad |  |

Polygon pointers are stored as indices: `VertexRAM` index for `Vertices[j]`, `PolygonRAM` index
for `LastStripPolygon` and `RenderPolygonRAM`, 0xFFFFFFFF for null.

### SPU.: sound

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u16 | 2 | Cnt |  |
| 0x2 | u8 | 1 | MasterVolume |  |
| 0x3 | u16 | 2 | Bias |  |
| 0x5 | s16[2] | 4 | OutputLastSamples | last mixed left/right pair |
| 0x9 | u32 | 4 | MixInterval | 0x400 or 0x2C0 system cycles |
| 0xD | bool32 | 4 | Mute | overwritten after load from POWCNT2 bit 0 |
| 0x11 | element x 16 | 16 x 105 = 1680 | Channels | channel 0-15 |
| 0x6A1 | element x 2 | 2 x 51 = 102 | Capture | capture unit 0, 1 |

Element of `Channels` (105 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32 | 4 | Cnt |  |
| 0x4 | u32 | 4 | SrcAddr |  |
| 0x8 | u16 | 2 | TimerReload |  |
| 0xA | u32 | 4 | LoopPos |  |
| 0xE | u32 | 4 | Length |  |
| 0x12 | u8 | 1 | Volume |  |
| 0x13 | u8 | 1 | VolumeShift |  |
| 0x14 | u8 | 1 | Pan |  |
| 0x15 | bool8 | 1 | KeyOn |  |
| 0x16 | u32 | 4 | Timer |  |
| 0x1A | s32 | 4 | Pos |  |
| 0x1E | s16[3] | 6 | PrevSample |  |
| 0x24 | s16 | 2 | CurSample |  |
| 0x26 | u16 | 2 | NoiseVal |  |
| 0x28 | s32 | 4 | ADPCMVal |  |
| 0x2C | s32 | 4 | ADPCMIndex |  |
| 0x30 | s32 | 4 | ADPCMValLoop |  |
| 0x34 | s32 | 4 | ADPCMIndexLoop |  |
| 0x38 | u8 | 1 | ADPCMCurByte |  |
| 0x39 | u32 | 4 | FIFOReadPos |  |
| 0x3D | u32 | 4 | FIFOWritePos |  |
| 0x41 | u32 | 4 | FIFOReadOffset |  |
| 0x45 | u32 | 4 | FIFOLevel |  |
| 0x49 | u32[8] | 32 | FIFO |  |

Element of `Capture` (51 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u8 | 1 | Cnt |  |
| 0x1 | u32 | 4 | DstAddr |  |
| 0x5 | u16 | 2 | TimerReload |  |
| 0x7 | u32 | 4 | Length |  |
| 0xB | u32 | 4 | Timer |  |
| 0xF | s32 | 4 | Pos |  |
| 0x13 | u32 | 4 | FIFOReadPos |  |
| 0x17 | u32 | 4 | FIFOWritePos |  |
| 0x1B | u32 | 4 | FIFOWriteOffset |  |
| 0x1F | u32 | 4 | FIFOLevel |  |
| 0x23 | u32[4] | 16 | FIFO |  |

### MIC.: microphone

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u8 | 1 | OpenMask | bit per client holding the microphone open |
| 0x1 | u32 | 4 | CycleCount |  |
| 0x5 | s16 | 2 | CurSample |  |
| 0x7 | u8 | 1 | StopMask |  |
| 0x8 | u32[3] | 12 | StopCount |  |

### SPIG, SPPW, SPFW, SPTS: SPI bus, power management, firmware flash, touch screen

`SPIG`:

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u16 | 2 | Cnt | SPICNT |

`SPPW`:

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | bool32 | 4 | Hold | chip-select held |
| 0x4 | u32 | 4 | DataPos |  |
| 0x8 | u8 | 1 | Index | selected register |
| 0x9 | u8 | 1 | Data |  |
| 0xA | u8[8] | 8 | Registers |  |
| 0x12 | u8[8] | 8 | RegMasks |  |

`SPFW`:

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | bool32 | 4 | Hold | chip-select held |
| 0x4 | u8 | 1 | CurCmd | flash command |
| 0x5 | u32 | 4 | DataPos |  |
| 0x9 | u8 | 1 | Data |  |
| 0xA | u8 | 1 | StatusReg |  |
| 0xB | u32 | 4 | Addr | flash address |

`SPTS`:

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u32 | 4 | DataPos |  |
| 0x4 | u8 | 1 | ControlByte | the touch screen does not save Hold or the touch position |
| 0x5 | u8 | 1 | Data |  |
| 0x6 | u16 | 2 | ConvResult |  |

### RTC.: real-time clock

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u16 | 2 | IO | last value of the RTC I/O register |
| 0x2 | u8 | 1 | Input |  |
| 0x3 | u32 | 4 | InputBit |  |
| 0x7 | u32 | 4 | InputPos |  |
| 0xB | u8[8] | 8 | Output |  |
| 0x13 | u32 | 4 | OutputBit |  |
| 0x17 | u32 | 4 | OutputPos |  |
| 0x1B | u8 | 1 | CurCmd |  |
| 0x1C | u8 | 1 | State.StatusReg1 |  |
| 0x1D | u8 | 1 | State.StatusReg2 |  |
| 0x1E | u8[7] | 7 | State.DateTime |  |
| 0x25 | u8[3] | 3 | State.Alarm1 |  |
| 0x28 | u8[3] | 3 | State.Alarm2 |  |
| 0x2B | u8 | 1 | State.ClockAdjust |  |
| 0x2C | u8 | 1 | State.FreeReg |  |
| 0x2D | u8 | 1 | State.IRQFlag |  |
| 0x2E | u8[2] | 2 | State.pad | struct padding, saved |
| 0x30 | u32 | 4 | State.MinuteCount |  |
| 0x34 | u8 | 1 | State.FOUT1 |  |
| 0x35 | u8 | 1 | State.FOUT2 |  |
| 0x36 | u8[3] | 3 | State.AlarmDate1 |  |
| 0x39 | u8[3] | 3 | State.AlarmDate2 |  |
| 0x3C | s32 | 4 | TimerError |  |
| 0x40 | u32 | 4 | ClockCount |  |

### WIFI

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | u8[8192] | 8192 | RAM | Wi-Fi RAM |
| 0x2000 | u16[2048] | 4096 | IO | register file, index = register offset / 2 |
| 0x3000 | bool32 | 4 | Enabled |  |
| 0x3004 | bool32 | 4 | PowerOn |  |
| 0x3008 | u16 | 2 | Random |  |
| 0x300A | s32 | 4 | TimerError |  |
| 0x300E | u8[256] | 256 | BBRegs |  |
| 0x310E | u8[256] | 256 | BBRegsRO |  |
| 0x320E | u8 | 1 | RFVersion |  |
| 0x320F | u32[64] | 256 | RFRegs |  |
| 0x330F | s32 | 4 | CurChannel |  |
| 0x3313 | u64 | 8 | USCounter |  |
| 0x331B | u64 | 8 | USCompare |  |
| 0x3323 | bool32 | 4 | BlockBeaconIRQ14 |  |
| 0x3327 | u32 | 4 | CmdCounter |  |
| 0x332B | u64 | 8 | USTimestamp |  |
| 0x3333 | element x 6 | 6 x 18 = 108 | TXSlots | order: LOC1, CMD, LOC2, LOC3, BEACON, CMD reply |
| 0x339F | u8[8192] | 8192 | TXBuffer |  |
| 0x539F | u8[2048] | 2048 | RXBuffer |  |
| 0x5B9F | u32 | 4 | RXBufferPtr |  |
| 0x5BA3 | s32 | 4 | RXTime |  |
| 0x5BA7 | u32 | 4 | RXHalfwordTimeMask |  |
| 0x5BAB | u32 | 4 | ComStatus |  |
| 0x5BAF | u32 | 4 | TXCurSlot |  |
| 0x5BB3 | u32 | 4 | RXCounter |  |
| 0x5BB7 | s32 | 4 | MPReplyTimer |  |
| 0x5BBB | u16 | 2 | MPClientMask |  |
| 0x5BBD | u16 | 2 | MPClientFail |  |
| 0x5BBF | u8[15360] | 15360 | MPClientReplies | 15 x 1024 |
| 0x97BF | u16 | 2 | MPLastSeqno |  |
| 0x97C1 | s32 | 4 | USUntilPowerOn |  |
| 0x97C5 | bool32 | 4 | IsMP |  |
| 0x97C9 | bool32 | 4 | IsMPClient |  |
| 0x97CD | u64 | 8 | NextSync |  |
| 0x97D5 | u64 | 8 | RXTimestamp |  |

Element of `TXSlots` (18 bytes):

| Offset | Type | Size | Field | Notes |
|---|---|---|---|---|
| 0x0 | bool32 | 4 | Valid |  |
| 0x4 | u16 | 2 | Addr |  |
| 0x6 | u16 | 2 | Length |  |
| 0x8 | u8 | 1 | Rate |  |
| 0x9 | u8 | 1 | CurPhase |  |
| 0xA | s32 | 4 | CurPhaseTime |  |
| 0xE | u32 | 4 | HalfwordTimeMask |  |

## Conditional parts

| Condition | Effect on the file |
|---|---|
| no cartridge | `NDSC` present with `CartType` and `CartChecksum` 0; no `NDCS` |
| cartridge type | changes the `NDCS` body (table above) |
| save size | `NDCS` length follows `SRAMLength` |
| empty slot 2 | `GBAC` holds 0, 0; no `GBCS` |
| DSi | config bit 0 set, no `GBAC`, `NC2i` and further DSi sections; not described here |

There are no version-dependent fields to support: the loader requires major 14 and minor 0.
The source still contains `IsAtLeastVersion(4, 1)` around `Polygon::Type`; it is always true.

## Loading a file

### Order of operations (`NDS.cpp:631-774`)

1. Header checks (magic, major, minor, length), in that order (`Savestate.cpp:70-115`).
2. `NDSG`, beginning with the config word. A mismatch returns with nothing changed.
3. Apply shared WRAM mapping (does nothing, see below), main RAM timings, slot-2 timings, Wi-Fi
   timings.
4. `DMA0`-`DMA7`, `ARM9`, `CP15`, `ARM7`, `NDSC`, `NDCS`, `GBAC`, `GPUG`, `GP2A`, `GP2B`, `GP3D`,
   `SPU.`, `MIC.`, `SPIG`, `SPPW`, `SPFW`, `SPTS`, `RTC.`, `WIFI`.
5. `GPU.SetPowerCnt(POWCNT1)`, `SPU.SetPowerCnt(POWCNT2 bit 0)`, `Wifi.SetPowerCnt(POWCNT2 bit 1)`.

There is no validation pass and no rollback. The Qt frontend saves the current machine to a
buffer before loading, but keeps it only for "undo" after a **successful** load; a failed load
leaves the machine partly overwritten (`EmuInstance.cpp:715-770`). Because that backup is a real
save, even a load that is rejected at the header has had the side effects of saving.

### Failures

The message column is what a new tool should print before refusing. A new tool should check
everything in this table **before** changing any machine state.

| Case | melonDS 94f9bf5 | Message for a new tool |
|---|---|---|
| file cannot be opened | frontend logs `Failed to open state file` | `savestate: cannot open <path>: <reason>` |
| shorter than 16 bytes | an empty file fails to read; otherwise a header read fails | `savestate: file is N bytes, the 16-byte header does not fit` |
| gzip-compressed | wrong-magic path | `savestate: file is gzip-compressed; decompress it before loading` |
| wrong magic | logs `expected magic number`, then continues into the config check with every read disabled | `savestate: bad magic XX XX XX XX, expected "MELN"` |
| major ≠ 14 | logs `bad version major N, expecting 14`; same continuation | `savestate: version M.m is not supported; this tool reads 14.0` |
| minor > 0 | logs `state from the future`; same continuation | same message |
| length field ≠ file size (truncation, trailing bytes) | logs `expected a length of A, got B` where A is the **file size** and B the header value; same continuation | `savestate: header says N bytes, file has M` |
| reserved bytes nonzero | ignored | warning: `savestate: reserved bytes at 0xOFF are not zero` |
| config word differs (DSi state on a DS, or the reverse) | logs `Expected config word %08X, got %08X. cannot load.`; nothing changed | `savestate: state has console config 0xX, this machine has 0xY` |
| section missing | logs `section NAME not found`; all later reads do nothing; post-load steps still run; load reported failed; machine left mixed | `savestate: section NAME is missing` |
| section out of order, duplicated, or unknown | accepted | refuse, or accept and warn: `savestate: unexpected section "TAG" at 0xOFF` |
| section length wrong but the next tag is still found | accepted; a short body reads into the following bytes | `savestate: section NAME has length N, expected M` |
| section length 0 while searching past it | **hangs** (`Savestate.cpp:377-392`) | same message |
| section length too large | later sections not found | same message |
| data cut short, header length patched to match | logs `N-byte read would exceed`; partial load as for a missing section; `FindSection` can read a few bytes past the buffer | `savestate: section NAME is truncated: need N more bytes` |
| different cartridge (type or checksum) | **succeeds silently**: the `NDSC` slot registers are applied, `NDCS` (cartridge state and save memory) is skipped, `SetLogicalNum` is skipped | `savestate: made with cartridge type 0xT checksum C, inserted is type 0xU checksum D` |
| state has a cartridge, none inserted (or the reverse) | same silent skip | `savestate: cartridge presence does not match` |
| same ROM, different BIOS, decrypted dump | checksum differs, so the same silent skip | the different-cartridge message |
| different slot-2 cartridge | `GBCS` silently skipped | `savestate: made with a different slot-2 cartridge` |
| save size differs, same cartridge checksum | logs `VERY BAD!!!! SRAM LENGTH DIFFERENT`, reallocates, loads; the save chip **type** stays that of the old size; the host save file is rewritten with the new size | `savestate: cartridge save is N bytes in the state, M for this cartridge` |
| absurd `SRAMLength` | allocates it; a failed allocation is an uncaught exception (*inferred*) | the same message |
| index or counter out of range (vertex, polygon, FIFO position, event `FuncID`, `NumVertices` > 10) | not checked: out-of-bounds access or wild call later | `savestate: FIELD = V at 0xOFF is out of range (limit W)` |
| bool field holds 2 or more | VarBool/Bool32 give true; channel `KeyOn` is read as a raw byte into a C++ `bool` (`SPU.cpp:387`), undefined above 1 | warning: `savestate: FIELD = V at 0xOFF is not 0 or 1` |

What the failures after the header look like in practice:

- **Wrong magic, version or length.** The load object is marked failed before the config word is
  read, so `NDS::DoSavestate` compares an uninitialised local (`NDS.cpp:642-644`). This is
  undefined behaviour. Normally it mismatches and nothing changes; if it happens to match,
  execution continues as in the partial load below (*inferred*).
- **Partial load.** Every `VarBool` and `Bool32` after the error stores an uninitialised value
  (`Savestate.cpp:201-222`), and the cartridge and slot-2 type checks compare uninitialised
  values. If the error happens before or inside `GP3D`, polygon vertex indices read as 0xFFFFFFFF,
  so the pointers become null, and the recompute loop dereferences them for every polygon with
  `NumVertices > 0` (`GPU3D.cpp:469-475`): a likely crash (*inferred*).

## A load changes things the file does not contain

| What | Detail |
|---|---|
| which memory both CPUs see as shared WRAM | **not changed by a load**, although the file holds `WRAMCnt`: the machine keeps the mapping it had (`NDS.cpp:725-733`, `1294-1297`; item 1 under "A load leaves stale") |
| the host's cartridge save file | the loaded save memory is written out on **every** successful load with a matching cartridge (`NDSCart/CartRetail.cpp:142-143`), replacing whatever the file held. A tool should print `savestate: loading replaced the contents of the cartridge save file` or make it optional |
| microphone device | input buffer cleared; host recording started if the state has a client open, otherwise stopped (`Mic.cpp:62-86`) |
| 2D video caches | VRAM copies zeroed and every block marked dirty; VRAM capture flags cleared; OAM and palette dirty flags set (`GPU.cpp:99-125`, `205-311`) |
| 3D renderer | "frame identical to the last one" cleared (`GPU3D.cpp:544`), but recomputed at the next `VBlank` while both 3D engines are on (`GPU3D.cpp:2425-2475`); the threaded renderer is stopped, restarted and renders again (`GPU_Soft.cpp:73-85`) |

## Recomputed after a load

| Value | From | Where |
|---|---|---|
| bus timing tables | `ExMemCnt`, `WifiWaitCnt`, fixed setup | `NDS.cpp:735-738` |
| slot-2 open-bus value | `ExMemCnt` | `NDS.cpp:1361-1397` |
| protection unit maps, TCM sizes and bases, per-page timings | CP15 registers | `CP15.cpp:97-147` |
| instruction fetch pointer and region | ARM `R15` | `ARM.cpp:254-268` |
| mode bit 4 of `CPSR` and of the five saved SPSRs | forced to 1 | `ARM.cpp:247-252` |
| VRAM mapping pointer tables | `VRAMMap_*` | `GPU.cpp:276-298` |
| `ScreenSwap`, 2D engine enables, 3D geometry and rendering enables | POWCNT1; the file's `ScreenSwap` is discarded | `GPU.cpp:1048-1063` |
| SPU mute | POWCNT2 bit 0 | `SPU.cpp:291-294` |
| Wi-Fi power | POWCNT2 bit 1; returns early if `PowerOn` already matches, so the host networking hooks are not called | `Wifi.cpp:331-373` |
| polygon `Degenerate` flag, clip matrix, current vertex/polygon RAM pointers | loaded 3D state | `GPU3D.cpp:460-475` |
| `LogicalNum` side effects | `SetLogicalNum` | `NDSCart.cpp:286-290` |

If the state has POWCNT1 bit 2 clear (3D rendering off), step 5 calls `ResetRenderingState`, which
**wipes the `Render*` registers just loaded** (`GPU3D.cpp:163-181`, `549-555`). All sample states
have both 3D units enabled.

## A load leaves stale

Values that keep whatever the machine held before the load. "Fresh" means a new process that
inserted the cartridge and direct-booted before loading, as the public reference harness
(`tools/refcore`) does, with memory zero-filled. "Running" means the same game loading between two
frames. The counts in the last column are over 123 sample states from one title.

| # | Stale value | Where | Matters when | Fresh | Running | Samples |
|---|---|---|---|---|---|---|
| 1 | **shared WRAM mapping**. `WRAMCnt` is read into the variable first, then `MapSharedWRAM(WRAMCnt)` returns at once because the value already matches. The ARM9 fetch pointer for code in 0x03xxxxxx is taken from the same stale mapping | `NDS.cpp:733`, `1296`; `ARM.cpp:256` | the state's `WRAMCnt` differs from the mapping in force | mapping 3 (set by direct boot, `NDS.cpp:298`); 0 if only reset (`NDS.cpp:477`) | the previous mapping | `WRAMCnt` = 3 in 123 of 123 |
| 2 | CPU interrupt request line (`IRQ`); `UpdateIRQ` is not called | `ARM.cpp:212-270`, `NDS.cpp:1400` | the state has `IME&1` and `IE&IF` set: not raised until the next interrupt register activity. Or the machine's line is set and the state's is not: a spurious interrupt if CPSR.I is clear | clear | previous line | line would be set: 0 of 123, either CPU |
| 3 | ARM9 code cycle cost `RegionCodeCycles`, computed from the pre-load protection unit because CP15 loads afterwards | `ARM.cpp:257`, `272-276` | the code page at `R15` differs in cacheability; lasts until the next jump | from direct-boot CP15 | from previous CP15 | not counted |
| 3a | ARM7 `CodeCycles` is rebuilt as `R15 >> 15`, which the live core sets only on jumps | `ARM.cpp:265-267` | execution crossed a 32 KiB boundary without a jump | recomputed | recomputed | not counted |
| 4 | `DataCycles`, `DataRegion` | not saved | block transfers with an empty register list, and accesses that end in a data abort; both charge the previous value | 0 | previous | not counted |
| 5 | CP15 trace process id | `CP15.cpp:648`, `770` | the game reads it back | 0 | previous | not counted |
| 6 | divide and square root operands and results | `NDS.cpp:631-774` (only the control words) | a result is read without a new write, or a state is taken mid-operation | melonDS leaves them uninitialised; the harness zeroes them | previous | operation pending: 0 of 123 |
| 7 | key state (`KeyInput`) and lid bit | `NDS.cpp:721` | until the frontend sets keys (every frame); the old value is the "previous" one for the keypad interrupt | all released | previous | - |
| 8 | touch position | `SPI.cpp:383-405` | until the frontend sets it (every frame) | uninitialised | previous | - |
| 9 | firmware flash contents | `SPI.cpp:116` | the game wrote to firmware | image as loaded | with the session's writes | - |
| 10 | 3D specular reciprocal table `SpecRecip[4]` | `GPU3D.cpp:1493`, `2025-2026` | a lit vertex is submitted before the next light vector command | 0 | previous | not counted |
| 11 | **first 3D frame shown after the load.** It was rendered at scanline 215, before the save point, and the colour buffer is not saved. Unthreaded renderer: frame 1 shows the loading machine's buffer | `GPU.cpp:1159-1171`, `GPU3D_Soft.cpp:119-123` | any 3D output | empty buffer | the old scene | engine A shows 3D in 123 of 123 |
| 11a | threaded renderer (Qt default): after the load it re-renders the loaded polygon list at once, against texture copies that were just zeroed; if the "identical" flag is set it keeps the old buffer | `GPU_Soft.cpp:80-85`, `GPU3D_Soft.cpp:90-96`, `1746-1805` | as above (*inferred*; behaviour of the thread not run) | | | |
| 12 | sprite line buffers for scanline 0, drawn during the last scanline of the previous frame | `GPU.cpp:1170`, `GPU2D_Soft.cpp:37-42` | sprites on line 0 of the first frame; also VRAM if display capture is on | no sprites | the old scene's | sprites enabled 123; capture on 0 |
| 13 | shadow stencil bits, which carry from frame to frame | `GPU3D_Soft.cpp:125`, `729-732` | shadow polygons | clear | previous | not counted |
| 14 | the "display FIFO is running" flag, rebuilt only at frame start | `GPU.h:803`, `GPU.cpp:1135` | display FIFO or its DMA in use and the frame start is skipped on CPU wakeup (*inferred*) | false | previous | not counted |
| 15 | sound resampler, its timer and the output ring | `SPU.cpp:253-262`, `1019-1046` | host audio only; the mix written to emulated memory by capture is not affected | silence | old audio plays | - |
| 16 | Wi-Fi access point state and RF channel tables | `WifiAP.cpp`, `Wifi.cpp:95-240` | only with Wi-Fi powered | reset values | previous | `PowerOn` false in 123 of 123 |
| 17 | cartridge KEY1 key buffer | `NDSCart.cpp:121-177` | only if `CmdEncMode` = 1 (during the boot handshake) | empty, or for a decrypted dump the table left by re-encrypting the secure area at insertion or direct boot (`NDSCart.cpp:334-363`, `525-552`) | previous | `CmdEncMode` = 2 in 123 of 123 |
| 18 | infrared cartridge position `IRPos` | `NDSCart/CartRetailIR.cpp:64-75` | state taken inside an infrared transfer | 0 | previous | - |
| 19 | BIOS images | not saved | different BIOS than at save time | as loaded | as loaded | - |

The RTC, the DMA channels, the timers, the scheduler and the SPU channels and capture units save
everything that affects emulation.

One effect runs the other way. A live write to the CP15 protection registers updates only the
regions whose bits changed (`CP15.cpp:468-565`), so a changed low-priority region overwrites an
overlapping higher one until a region register is written, or until a control register write changes
bits 0, 2 or 12, which also re-applies all regions (`CP15.cpp:457-460`). A load rebuilds all regions in priority
order (`CP15.cpp:97-101`). A port that must match has to implement both behaviours.

A port that reproduces the reference has to choose which column it reproduces. Item 1 is the one
that changes what the game does: a state saved with `WRAMCnt` other than 3 would run with the wrong
memory mapped under the harness.

## What saving changes

Saving reads the machine, with these exceptions: the "3D frame identical" flag is cleared, the
VRAM capture flags are zeroed, and the threaded renderer is synchronised and then renders again
(`GPU.cpp:205-311`, `GPU3D.cpp:544`). With the unthreaded software renderer and both 3D engines on,
clearing the flag has no effect: `GPU3D::VBlank` recomputes it at line 192, before the renderer reads
it at line 215 (`GPU3D.cpp:2425-2475`). The cleared flag survives, and forces one 3D re-render of the
same scene, only if a 3D engine is off at that VBlank. The cartridge save file is not written.

## Writing a byte-identical state

- Write the sections in the order above, with the header length equal to the file size and each
  section length including its 16-byte header. Write reserved words as 0.
- Write bool fields as 0 or 1. melonDS normalises other values on load, so it would do the same
  on re-save. Channel `KeyOn` is the exception: it is copied raw.
- Keep these verbatim, because they are saved although nothing meaningful put them there: 3D
  command entry padding and unused FIFO slots, main RAM above 4 MiB, the RTC padding bytes,
  inactive scheduler slots, unused vertex and polygon entries, and registers that reset never
  initialises (such as `BlendAlpha`).
- A load followed by a save in melonDS can differ from the input in `ScreenSwap`, `Mute`, the 3D
  enables and `Render*` registers (all recomputed from POWCNT), and in the whole cartridge part if
  the cartridge does not match.
- The position of the machine in time is the end of a frame: the Qt frontend saves and loads
  between `RunFrame` calls (`frontend/qt_sdl/EmuThread.cpp:620`).

## Verification

A read-only parser was written from the tables above and run over 123 sample states produced by
melonDS (stored gzipped by the tool that made them).

| Check | Result |
|---|---|
| files parsed | 123 of 123 |
| sections found in the order above, lengths as specified | 123 of 123 |
| bytes not accounted for | 0 in every file |
| re-encoded from typed fields, identical to the input | 123 of 123 |
| file length | 0x126458D in all |
| nonzero 3D command padding | 32 files |
| nonzero main RAM above 4 MiB, nonzero RTC padding | 0 files |
| at least one sound channel running | 92 files |
| capture unit running, microphone open, divide or square root busy | 0 files |
| `WRAMCnt` | 3 in 123 |

A parser cannot tell two neighbouring fields of equal size apart, so the field order was also
compared with the order of the save calls in the source. Not exercised by any sample: other
cartridge types, a slot-2 cartridge, no cartridge, DSi, and every failure case in the table above.
The sample set comes from one cartridge and one machine configuration.
