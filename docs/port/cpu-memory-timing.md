# Port map: CPU, memory and timing

This describes what melonDS at commit 94f9bf5 does in `ARM.*`, `ARMInterpreter*.*`, `ARM_InstrTable.h`, `CP15.cpp`, `NDS.*`, `DMA*.*` and the small headers they use. DSi, JIT, cheats and the GDB stub's own protocol are left out. Where a DSi branch sits in shared code, only what remains without it is described.

Citations are `file:line` relative to melonDS `src/`; `ALU.cpp` and `LoadStore.cpp` are short for `ARMInterpreter_ALU.cpp` and `ARMInterpreter_LoadStore.cpp`. "Inferred" marks anything I worked out rather than read. Hardware behaviour is mentioned only where the source or [hardware-tests.md](../research/hardware-tests.md) says so.

"Sysclock" means the 33.513982 MHz system clock. ARM9 timestamps count at twice that (`ARM9ClockShift = 1`, `NDS.cpp:438-551` sets it in reset). ARM7 timestamps, the scheduler, timers and DMA tables count sysclocks.

## 0. What breaks an exact match first

1. The CPU that runs next, and for how long, comes from the scheduler slice (64 sysclocks, plus up to 7 to reach an event), and the ARM9 may overshoot it by one instruction or DMA unit (section 1).
2. A pending IRQ is checked only after an instruction, or when a halted CPU wakes. An IRQ raised between slices is taken one instruction late (section 6).
3. `Cycles` of an instruction that halts the CPU is not added. It carries into the next instruction and into savestates (section 6).
4. Code fetch cost comes from `CodeCycles`/`RegionCodeCycles`, which are only recomputed on jumps. Crossing into another region without a jump keeps the old cost (sections 7, 8).
5. ARM9 `NextInstr[]` and `CurInstr` in Thumb hold full 32-bit words with junk in the upper half, and they are saved (section 6).
6. Savestate load does not restore the shared WRAM mapping, `IRQ`, the DIV/SQRT operands and results, or key input (sections 4, 10, 13; [savestate-format.md](savestate-format.md)).
7. Empty register lists, base-in-list cases, `rd == 15` cases and data aborts have specific, odd results (section 15).
8. `EORS Rd, Rn, Rm, LSR #odd` runs as `ROR` (section 15).
9. 64-bit SQRT is wrong for inputs of 2^62 and above, and 32-bit DIV overflow leaves the old remainder (section 13).
10. DMA timing uses hand-written burst tables indexed by a saved counter (section 14).

## 1. Time base and run loop

### State

| Field | Type | Saved | Notes |
|---|---|---|---|
| `ARM9Timestamp`, `ARM9Target`, `ARM7Timestamp`, `ARM7Target` | u64 ×4 | yes | ARM9 pair in ARM9 clocks |
| `SysTimestamp` | u64 | yes | sysclocks |
| `ARM9ClockShift` | u32 | no | 1 on DS |
| `CurCPU` | int | no | 0 while the ARM9 half runs, 1 during the ARM7 half and event dispatch (`NDS.cpp:984,1014`) |
| `CPUStop` | u32 | yes | bits 0-3 DMA9 channels, 16-19 DMA7, 29 wakeup, 30 sleep, 31 GXFIFO stall (`NDS.h:162-187`) |
| `TimerTimestamp[2]` | u64 ×2 | yes | section 3 |
| `FrameStartTimestamp`, `LastSysClockCycles` | u64 | yes | the second is used only by debug messages (section 11) |
| `NumFrames`, `NumLagFrames`, `LagFrameFlag` | u32, u32, bool | yes | `LagFrameFlag` is cleared by ARM9 reads of the key register (`NDS.cpp:2830,2943,3065`) |
| `Running` | bool | no | frontend control |
| `RunningGame` | bool | yes | set when the ARM9 jumps to the cart's entry address (`NDS.cpp:1634-1650`) |

`NDS::DoSavestate` is at `NDS.cpp:631-774`.

### Interface

`RunFrame` (`NDS.cpp:1077-1093`) picks the plain or GDB instantiation of `RunFrame<mode>` (`NDS.cpp:925-1075`). It calls `GPU.StartFrame`, `ARMv5/ARMv4::Execute`, `DMA::Run`, `NDSCart` DMA indirectly, `RunTimers`, `GPU3D.Run`, `RunSystem` and `SPU.BufferAudio`.

### Exact behaviour

Frame loop, in order (`NDS.cpp:930-1074`):

1. `FrameStartTimestamp = SysTimestamp`, `TotalScanlines = 0`, `LagFrameFlag = true`.
2. `frametarget = SysTimestamp + 560190` (used only when asleep).
3. If not sleeping: call `GPU.StartFrame()` unless `CPUStop` has the wakeup bit, then clear that bit.
4. Loop slices while `TotalScanlines == 0`:
   - `target = NextTarget()`, `ARM9Target = target << 1`, `CurCPU = 0`.
   - ARM9 side, exactly one of:
     - GX stall: `ARM9Timestamp = min(ARM9Target, ARM9Timestamp + (GPU3D.CyclesToRunFor() << 1))` (`NDS.cpp:986-992`).
     - DMA active: `DMAs[0].Run()`, then channels 1, 2, 3, each only if the GX stall bit is still clear (`NDS.cpp:993-998`).
     - `ARM9.Execute()`.
   - `RunTimers(0)`, then `GPU3D.Run()`.
   - `target = ARM9Timestamp >> 1` (the ARM9's real position, overshoot included, odd half dropped), `CurCPU = 1`.
   - `while (ARM7Timestamp < target)`: `ARM7Target = target`; run DMA channels 4-7 or `ARM7.Execute()`; `RunTimers(1)` (`NDS.cpp:1016-1038`).
   - `RunSystem(target)`.
   - Break if sleeping.
5. If the sleep break left `TotalScanlines == 0`, go back to step 2.
6. `SPU.BufferAudio()`, `NumFrames++`, count lag, return `TotalScanlines` (263 if `Running` was cleared).

`NextTarget` (`NDS.cpp:816-839`): take the smallest timestamp of all scheduled events. Return it if it is below `SysTimestamp + 64 + 8`, else return `SysTimestamp + 64`. So a slice can be 71 sysclocks. If an event is already overdue, the target is in the past.

Alternation and overrun:

- The ARM9 runs first. It stops at the first instruction boundary at or past `ARM9Target`. There is no cap on the overshoot.
- The ARM7 then runs to the ARM9's actual position, and may overshoot that by one instruction or DMA unit. `ARM7Timestamp` stays ahead into the next slice.
- `SysTimestamp` becomes the ARM9's position.
- `ARM7Target` is reset to `target` on every inner iteration, so a `Reschedule` during the ARM7 half shortens only the current `Execute` or `Run` call (`NDS.cpp:1018`).
- A halted, not yet interrupted CPU gets `timestamp = target` by assignment (`ARM.cpp:612,752`). If an overshoot had already put it past the target, this would move it backwards (inferred; needs a past-due event after a long stall).

Sleep loop (`NDS.cpp:940-965`): `target = NextTargetSleep()` (SPU and RTC events only, `NDS.cpp:866-887`), capped to `frametarget`. All CPU, timer and GPU3D timestamps are set to it. `RunSystemSleep` (`NDS.cpp:889-923`) runs only the RTC event; every other overdue event, SPU included, has its timestamp pushed forward by the elapsed time. If the frame target is reached, `GPU.BlankFrame()` sets `TotalScanlines = 263`.

## 2. Event scheduler

### State

`SchedList[25]`, each `{EventFunc Funcs[3]; void* That; u64 Timestamp; u32 FuncID; u32 Param}`, and `u32 SchedListMask`. Saved: `Timestamp`, `FuncID`, `Param` for all 25 slots, then the mask ([savestate-format.md](savestate-format.md)). `Funcs` and `That` are registered at construction.

### Interface

`RegisterEventFuncs` (`NDS.cpp:1109`), `ScheduleEvent` (`1131-1157`), `CancelEvent` (`1159`), `RunSystem` (`841-864`), `Reschedule` (`1095-1107`).

DS event ids, from `NDS.h:55-87`. Ids 12-24 are DSi only but occupy savestate slots.

| Id | Event | Functions (FuncID) | Delay in sysclocks | Periodic | Set at |
|---|---|---|---|---|---|
| 0 | LCD | 0 StartHBlank, 1 StartScanline, 2 FinishFrame | 1584 to HBlank, 546 to next line | yes | `GPU.cpp:1180-1182,1337` |
| 1 | SPU | Mix | 1024 at reset, then `MixInterval` (704 or 1024), param = half | first no, then yes | `SPU.cpp:252,1016` |
| 2 | Wifi | USTimer | computed with error accumulator | first no, then yes | `Wifi.cpp:319-328` |
| 3 | RTC | ClockTimer | `(33513982 + TimerError) >> 15` | first no, then yes | `RTC.cpp:513-523` |
| 4 | DisplayFIFO | DisplayFIFO | 32 at line start, then 48 per 8 pixels | no, then yes | `GPU.cpp:1121,1260` |
| 5, 7 | Cart ROM transfer 9, 7 | 0 receive, 1 send, 2 end | 5 or 8 × byte delay | no | `NDSCart.cpp:815-940` |
| 6, 8 | Cart SPI transfer 9, 7 | done | `8 * (8 << (cnt & 3))` | no | `NDSCart.cpp:1128` |
| 9 | SPI | done | `8 * (8 << (cnt & 3))` | no | `SPI.cpp:564` |
| 10 | DIV | DivDone | 18 (32/32), else 34 | no | `NDS.cpp:1873` |
| 11 | SQRT | SqrtDone | 13 | no | `NDS.cpp:1921` |

### Exact behaviour

- Scheduling an id that is already scheduled does nothing but log (`NDS.cpp:1133-1137`).
- Periodic: `Timestamp += delay`, from the slot's previous value, even if that is in the past.
- One-shot: `Timestamp = now + delay`, where `now` is `ARM9Timestamp >> 1` if `CurCPU == 0`, else `ARM7Timestamp` (`NDS.cpp:1143-1149`). The running instruction's `Cycles` are not yet in `now`. During `RunSystem`, `CurCPU` is still 1, so handlers schedule relative to the ARM7's position.
- After scheduling, `Reschedule(ts)`: on the ARM9, lower `ARM9Target` to `ts << 1` if earlier; on the ARM7, lower `ARM7Target`.
- `RunSystem` sets `SysTimestamp`, copies the mask, then walks ids upward. An id in the copy whose live timestamp is due is cleared and called. So ties run in ascending id order; an event scheduled by a handler waits for the next pass, unless its id is higher than the running one and was in the copy (cancelled and rescheduled), when it runs in this pass if due; and an event cancelled by an earlier handler in the same pass still runs if its old timestamp is due, because only the copied mask is tested (`NDS.cpp:845-863`).

## 3. Timers

### State

8 × `Timer {u16 Reload; u16 Cnt; u32 Counter; u32 CycleShift}` (`NDS.h:189-195`), `u8 TimerCheckMask[2]`, `u64 TimerTimestamp[2]`. All saved. `Counter` holds the visible value shifted left by 10.

### Interface and behaviour

`RunTimers` is called after every CPU slice (`NDS.cpp:1010,1037`), on counter reads and on control writes.

- `cycles = (s32)(now - TimerTimestamp[cpu])`, run timers 0-3 whose mask bit is set, in order, then add `cycles` (`NDS.cpp:1697-1713`).
- `RunTimer`: `Counter += cycles << CycleShift` in u32; `while (Counter >> 26) { Counter -= 1<<26; overflow }` (`NDS.cpp:1685-1695`).
- Overflow (`NDS.cpp:1652-1683`): `Counter += Reload << 10`, IRQ if `Cnt` bit 6, then cascade: while the next timer of the same CPU has `(Cnt & 0x84) == 0x84`, add `1<<10`; if it passed bit 26, set `Counter = Reload << 10`, raise its IRQ and continue.
- `TimerStart` (`NDS.cpp:1725-1745`): `RunTimers` first; store `Cnt`; `CycleShift = 10 - {0,6,8,10}[Cnt & 3]`; on a 0 to 1 enable edge `Counter = Reload << 10`; the mask bit is set only if `(Cnt & 0x84) == 0x80`.
- So a timer 0 with the count-up bit set never counts.
- Writing the reload register does not run timers first.
- A read returns the value as of the current instruction's start (`NDS.cpp:1717-1723`; `Cycles` are not in the timestamp yet).
- A timer IRQ is raised when the timer is next run, so up to a slice late.

## 4. Interrupts, halt, stop, sleep

### State

`u32 IME[2], IE[2], IF[2]` (saved; `IE2/IF2` are DSi but also saved), `u8 PostFlag9, PostFlag7`, and per CPU `Halted`, `IRQ`, `IdleLoop` bytes overlaid on `u32 StopExecution` (`ARM.h:154-189`). Only `Halted` is saved.

### Behaviour

- `UpdateIRQ(cpu)`: `IRQ = (IME & 1) ? !!(IE & IF) : 0` (`NDS.cpp:1400-1414`). Level, not edge.
- `SetIRQ` sets `IF`, calls `UpdateIRQ`, and, for the ARM7 while asleep, if `IE[1]` has the bit (IME ignored) clears sleep, sets wakeup and calls `GPU.Restart3DFrame` (`NDS.cpp:1416-1430`).
- IRQ numbers: VBlank 0, HBlank 1, VCount 2, timers 3-6, RTC 7, DMA 8-11, keypad 12, GBA slot 13, IPC sync 16, send done 17, receive 18, card done 19, card IREQ 20, GXFIFO 21, lid 22, SPI 23, wifi 24 (`NDS.h:105-129`).
- `HaltInterrupted`: ARM9 needs `IME & 1` and `IE & IF`; ARM7 needs only `IE & IF` (`NDS.cpp:1450-1465`).
- `Halt(h)` sets `Halted = h`, except `Halt(2)` while `Halted == 1` does nothing (`ARM.h:82-86`). 1 = wait for interrupt, 2 = stopped by DMA/GX/sleep.
- Sources of halt: CP15 wait-for-interrupt (`CP15.cpp:604`), ARM7 `HALTCNT` 0x80 (`NDS.cpp:3929-3936`), `StopCPU` on DMA start (`NDS.cpp:1467-1479`), sleep (sets `CPUStop` bit 30 and halts the ARM7 only, `NDS.cpp:1513-1519`), and `GXFIFOStall` (only when `CurCPU == 1`).
- `GXFIFOStall` (`NDS.cpp:1487-1506`): sets the stall bit; if `CurCPU == 1` halts the ARM9, else only flags executing DMA channels to stop. A CPU store that fills the FIFO therefore does not stop the ARM9 at once; it runs to the end of its slice, with further entries going to a 64-entry stall queue (`GPU3D.h:186`; overflow of that queue is dropped by `FIFO::Write`, `FIFO.h:61-63`).
- `HALTCNT` (8-bit only, `NDS.cpp:3929`): top bits 0x80 halt, 0xC0 sleep, 0x40 GBA mode (stops).
- `IF` write clears the written bits. On the ARM9 it then calls `GPU3D.CheckFIFOIRQ`, which sets or clears the GXFIFO bit from `GXSTAT` bits 30-31, whatever was written (1: set while the command FIFO holds under 128 entries; 2: set while it is empty; otherwise clear) (`NDS.cpp:3391-3392,3552`; `GPU3D.cpp:2392-2404`).
- The ARM7 has no 16-bit case for `IF` at 0x214/0x216: writes are not applied and reads return 0 (`NDS.cpp:3743-3745,4057-4060`). The 8-bit switches of both CPUs handle only `IME` among the interrupt registers (`NDS.cpp:3231,3920`).
- Key interrupts (`NDS.cpp:1176-1217`) are evaluated only when the frontend changes keys, not on `KEYCNT` writes. `SetKeyMask` replaces `KeyInput` bits 0-9 and 16-17 (0 = pressed). Then, for each CPU with `KEYCNT` bit 14: `mask = KEYCNT & 0x3FF`; the keys match if `(key & mask) == 0` when bit 15 is set, else if `(key & mask) != mask`. IRQ 12 is raised only when the match goes from false to true.
- Every `SetLidClosed(false)` call raises IRQ 22 on the ARM7 (`NDS.cpp:1225-1242`).

## 5. ARM core state, reset, boot and savestate

### State, per CPU

| Field | Type | Saved |
|---|---|---|
| `Num` | u32 (0 ARM9, 1 ARM7) | no |
| `Cycles` | s32, pending cost | yes |
| `Halted` (union with `IRQ`, `IdleLoop`) | u8 in u32 | `Halted` only, as u32 |
| `CodeRegion`, `CodeCycles` | u32, s32 | no; ARM7 rebuilds them on load, ARM9 does not |
| `DataRegion`, `DataCycles` | u32, s32 | no |
| `R[16]`, `CPSR` | u32 | yes |
| `R_FIQ[8]` (R8-R14, SPSR), `R_SVC/ABT/IRQ/UND[3]` | u32 | yes |
| `CurInstr`, `NextInstr[2]` | u32 | yes |
| `ExceptionBase` | u32 | yes |
| `CodeMem {u8* Mem; u32 Mask}` | pointer | derived |

Byte layout: [savestate-format.md](savestate-format.md) (`ARM.cpp:212-270`). The ARM9 also appends a `CP15` section.

### Behaviour

Reset (`ARM.cpp:157-209`): `Cycles`, `Halted`, `IRQ`, all registers and banks 0; SPSRs 0x10; `CPSR` 0xD3; `ExceptionBase` 0xFFFF0000 (ARM9) or 0; then jump there. `CodeRegion`, `CodeCycles`, `DataRegion`, `DataCycles`, `CurInstr` are not cleared. The jump charges its refill into `Cycles`, and so do the two jumps of direct boot; nothing clears it, so the first instruction carries it.

`NDS::Reset` order (`NDS.cpp:438-551`): CP15 reset, timestamps, `InitTimings`, clear RAM, `MapSharedWRAM(0)`, `ExMemCnt` 0x6000 and `SetGBASlotTimings`, IRQ registers, power registers, `ARM7BIOSProt` 0, IPC, `DivCnt`/`SqrtCnt`, `ARM9.Reset`, `ARM7.Reset`, `CPUStop` 0, then timers, DMA, `DMA9Fill`, scheduler, `KeyInput` 0x007F03FF, `KeyCnt` 0, `RCnt` 0, devices. `MapSharedWRAM` returns early when the value is unchanged (`NDS.cpp:1296-1297`), so on a second reset with `WRAMCnt` already 0 nothing is remapped, which is harmless. `DivNumerator`, `DivDenominator` and the results are never cleared.

Direct boot (`NDS.cpp:293-436`), in order: map WRAM mode 3; copy the Nintendo logo into the ARM9 BIOS if that is not a known native one; write the cart header to 0x027FFE00 and the cart ID, CRCs and other constants into main RAM; load the ARM9 binary (secure area decrypted) and the ARM7 binary; set `ARM7BIOSProt` 0x1204; run the firmware's direct boot setup; write CP15 (control 0x00052078, cache and permission registers, the eight PU regions, DTCM 0x0300000A, ITCM 0x20); run the cart's direct boot setup; set `R12`, `R13`, `R14`, `R_IRQ[0]` and `R_SVC[0]` for both CPUs; jump to the cart entry points; set `EXMEMCNT` to 0xE880 for both CPUs (both slots to the ARM7), `POSTFLG` 1, `POWCNT` 0x820F/1, `RCNT` 0x8000, both cart SPI control registers 0x8000, sound bias 0x200, `WIFIWAITCNT` 0x30. The CPUs are still in supervisor mode, so `R13` is the supervisor stack and `R_SVC[0]` is what user and system mode will see (see mode switches below). Copy the constants from the source.

Load (`ARM.cpp:242-269`): force bit 4 in `CPSR` and every SPSR. ARM9: rebuild `CodeMem` from `R[15]`, set `RegionCodeCycles` from `MemTimings[R15 >> 12][0]`, select the PU map by mode. ARM7: `CodeRegion = R15 >> 24`, `CodeCycles = R15 >> 15`.

Order quirk: `RegionCodeCycles` is computed before the `CP15` section is read (`ARM.cpp:272-277`), so it comes from the pre-load CP15 state, and `UpdateRegionTimings` never refreshes it. It changes at the next jump.

Mode switches (`ARM.cpp:448-525`): nothing happens if `mode & 0x1F` is unchanged. Only 0x11, 0x12, 0x13, 0x17 and 0x1B have banks. Banking is by swap: the old mode's bank array is swapped with R13-R14 (R8-R14 for FIQ), then the new mode's. So while the CPU is in such a mode, that mode's array holds the user/system values, and it is saved that way. The SPSR (element 2, or 7 for FIQ) is not swapped. The ARM9 also switches PU map between user and privileged on real (non-phony) switches. `RestoreCPSR` (`ARM.cpp:406-446`) takes the SPSR of the current mode (0x14-0x17 use abort, 0x18-0x1B undefined); in user or system it warns and only forces bit 4.

## 6. Execute loop, pipeline, exceptions

### Loop

`ARMv5::Execute` `ARM.cpp:592-724`, `ARMv4::Execute` `ARM.cpp:732-866`.

On entry, if `Halted`:

- 2: clear and run.
- else if `HaltInterrupted`: clear, and if `IME & 1`, `TriggerIRQ()`.
- else `timestamp = target` and return.

Each iteration while `timestamp < target`:

| Step | ARM state | Thumb, ARM9 | Thumb, ARM7 |
|---|---|---|---|
| advance | `R15 += 4` | `R15 += 2` | `R15 += 2` |
| shift pipeline | `CurInstr = NextInstr[0]; NextInstr[0] = NextInstr[1]` | same | same |
| prefetch | `NextInstr[1] = CodeRead32(R15)` | if `R15 & 2`: `NextInstr[1] >>= 16; CodeCycles = 0`; else `CodeRead32(R15)` | `CodeRead16(R15)` |
| decode index | `((CurInstr>>4) & 0xF) \| ((CurInstr>>16) & 0xFF0)` | `(CurInstr >> 6) & 0x3FF` | `CurInstr >> 6` |

Then, in this order (`ARM.cpp:702-720`):

1. If `Halted`: if it is 1 and `timestamp < target`, set `timestamp = target`. Break. `Cycles` is left pending and the IRQ check is skipped.
2. If `IRQ`, `TriggerIRQ()`.
3. `timestamp += Cycles; Cycles = 0`.

After the loop, `Halted == 2` is cleared.

Consequences:

- Interrupts are sampled after an instruction (including a condition-failed one) and on wake from halt. Nothing samples before the first instruction of a slice on a running CPU.
- A store that starts DMA halts with value 2: its cycles are added with the next instruction after the CPU resumes, and no IRQ is taken until that one has run.
- While executing, `R15` is the instruction address + 8 (ARM) or + 4 (Thumb).

### Conditions

`ConditionTable` (`ARM.cpp:90-108`), indexed by condition, tested with bit `CPSR >> 28`: `F0F0 0F0F CCCC 3333 FF00 00FF AAAA 5555 0C0C F3F3 AA55 55AA 0A05 F5FA FFFF 0000`. A failed condition costs `AddCycles_C`. On the ARM9 only, a failed condition with `(CurInstr & 0xFE000000) == 0xFA000000` runs `BLX imm` (`ARM.cpp:693-696`). On the ARM7 condition 0xF never executes.

### Jumps and refill

ARM9 `JumpTo(addr, restorecpsr)` (`ARM.cpp:294-360`):

1. With `restorecpsr`: `RestoreCPSR`, then bit 0 of `addr` is taken from the new T bit. Otherwise bit 0 selects Thumb (and sets or clears T).
2. `RegionCodeCycles = MemTimings[addr >> 12][0]`. `CodeMem` is rebuilt only if `addr >> 24` differs from `R15 >> 24`.
3. Thumb: `R15 = addr + 2`. If `addr & 2`: `NextInstr[0] = CodeRead32(addr-2, true) >> 16`, `NextInstr[1] = CodeRead32(addr+2, false)`, two charges. Else one `CodeRead32(addr, true)`, `NextInstr[1] = NextInstr[0] >> 16`, one charge. `NextInstr[0]` keeps all 32 bits.
4. ARM: `addr &= ~3`, `R15 = addr + 4`, two fetches, the first with `branch = true`.
5. `Cycles += CodeCycles` for each charged fetch.
6. If `PU_Map[addr >> 12]` lacks the execute bit, `PrefetchAbort`. Only jumps check this.

ARM7 `JumpTo` (`ARM.cpp:362-404`): `CodeRegion = addr >> 24`, `CodeCycles = addr >> 15` (a table index, not a cycle count). Thumb: `R15 = addr + 2`, two halfword fetches, `Cycles += T7[i][0] + T7[i][1]`. ARM: `R15 = addr + 4`, `Cycles += T7[i][2] + T7[i][3]`. `T7` is `ARM7MemTimings`.

### Exception entry

| Source | New CPSR | R14 | Vector | Extra cycles |
|---|---|---|---|---|
| IRQ (`ARM.cpp:527-548`) | `(cpsr & ~0xFF) \| 0xD2`; skipped if I set | `R15` (+2 in Thumb) | base+0x18 | refill only |
| Undefined (`ARMInterpreter.cpp:37-70`) | `(cpsr & ~0xBF) \| 0x9B` | `R15-4` / `R15-2` | base+0x04 | refill only |
| SVC (`ARMInterpreter.cpp:267-289`) | `(cpsr & ~0xBF) \| 0x93` | `R15-4` / `R15-2` | base+0x08 | refill only |
| Prefetch abort (`ARM.cpp:550-571`) | `(cpsr & ~0xBF) \| 0x97` | `R15` (+2 in Thumb) | base+0x0C | refill; stops emulation if the vector is not executable |
| Data abort (`ARM.cpp:573-585`) | same | `R15` (+4 in Thumb) | base+0x10 | refill |

SPSR of the new mode gets the old CPSR.

`PrefetchAbort` runs inside `JumpTo`, after the refill was charged, so its `R15` and T bit are those of the jump target. Anything the handler writes after its jump (`R14` in `BLX reg`, `R13` in `POP`) then goes into abort-mode registers. If the vector is not executable, the mode has already switched but SPSR and `R14` are not written.

### Plain and GDB variants

The only differences are `GdbCheckB` on entry, `GdbCheckC` before each instruction and `CheckGdbIncoming` once per frame-loop iteration (`ARM.cpp:595,663,679,736,802,817`; `NDS.cpp:968-972`). Those call the stub. By reading the code, timing and behaviour are the same unless the debugger halts or writes state (a PC write goes through `JumpTo`, which adds cycles). Not tested by running. The port needs only the plain variant.

## 7. Cycle accounting

### Code side

ARM9, `CodeRead32(addr, branch)` (`CP15.cpp:784-815`):

- `addr < ITCMSize`: cost 1, read ITCM mirrored every 32 KiB.
- else cost = `RegionCodeCycles`. If that is 0xFF (cacheable): 3 if `branch` or `addr & 0x1F == 0`, else 1.
- Data comes from `CodeMem` if set, else the bus. DTCM is invisible to fetches. No permission check.
- `CodeMem` is set only for main RAM (mask 0x3FFFFF), a mapped shared WRAM view, and the BIOS page at 0xFFFF0000 (mask 0xFFF) (`NDS.cpp:2320-2350`). The fetch is `Mem[addr & Mask]` with no range check, so running off the end of the region reads its mirror.

`CodeCycles` set by the prefetch in step "prefetch" of the loop is what `AddCycles_*` charges, so an instruction pays for the fetch made while it sits in execute, two slots ahead.

`CodeMem` and `RegionCodeCycles` go stale: they change only on jumps (and load), not on sequential crossing of a 4 KiB page or 16 MiB region, nor when CP15 or `WRAMCNT` changes.

ARM7 fetches do not set any cost; `AddCycles_*` looks up `T7[CodeCycles]` using the index frozen at the last jump.

### Data side

ARM9 (`CP15.cpp:818-1034`), `DataRead8/16/32`, `DataWrite8/16/32`:

1. PU check (bit 0x01 read, 0x02 write). On failure: `DataAbort` and return. The destination, `DataCycles` and `DataRegion` are untouched, and the instruction handler carries on (section 15).
2. `DataRegion = addr` (before aligning).
3. ITCM if `addr < ITCMSize`, cost 1. Else DTCM if `(addr & DTCMMask) == DTCMBase`, cost 1. ITCM wins.
4. Else bus, `DataCycles = MemTimings[addr >> 12][1]` (8/16) or `[2]` (32).

`DataRead32S`/`DataWrite32S` (sequential): no PU check, do not set `DataRegion`, `DataCycles +=` 1 for TCM or `[3]`.

ARM7 (`ARM.cpp:1122-1186`): align, access, `DataRegion = aligned addr`, `DataCycles = T7[addr >> 15][0]` (8/16) or `[2]` (32); sequential adds `[3]` and leaves `DataRegion`.

### Merge formulas

ARM9 (`ARM.h:266-303`). `cC = (R15 & 2) ? 0 : CodeCycles`, `cD = DataCycles`.

| Call | Adds |
|---|---|
| C | `cC` |
| CI(n) | `cC + n` |
| CDI and CD | `max(cC + cD - 6, max(cC, cD))` |

`R15` and `CodeCycles` are read when the call is made, which matters after a `JumpTo` or a write to `R15`.

ARM7 (`ARM.cpp:1189-1249`). `i = CodeCycles`, `s = T7[i][thumb ? 1 : 3]`, `n = T7[i][thumb ? 0 : 2]`, `d = DataCycles`, `m(a,b) = max(a + b - 3, max(a, b))`, `dm = (DataRegion >> 24) == 2`, `cm = CodeRegion == 2`.

| Call | Adds |
|---|---|
| C | `s` |
| CI(k) | `n + k` |
| CDI, dm and cm | `n + d` |
| CDI, dm only | `m(n+1, d)` |
| CDI, cm only | `m(n, d+1)` |
| CDI, neither | `n + d + 1` |
| CD, dm and cm | `n + d` |
| CD, exactly one | `m(n, d)` |
| CD, neither | `n + d` |

`thumb` is the T bit at call time.

No register interlocks and no pipeline interlocks are modelled.

## 8. CP15, protection unit and TCM

### State (ARM9 only)

| Field | Type | Saved |
|---|---|---|
| `CP15Control`, `DTCMSetting`, `ITCMSetting` | u32 | yes |
| `ITCM[32768]`, `DTCM[16384]` | u8 | yes |
| `PU_CodeCacheable`, `PU_DataCacheable`, `PU_DataCacheWrite`, `PU_CodeRW`, `PU_DataRW` | u32 | yes |
| `PU_Region[8]` | u32 | yes |
| `ITCMSize`, `DTCMBase`, `DTCMMask` | u32 | derived |
| `PU_PrivMap`, `PU_UserMap` | u8 [1 MiB] each | derived |
| `MemTimings[1 MiB][4]` | u8 | derived |
| `RegionCodeCycles` | s32 | derived at jumps |
| `RNGSeed`, `TraceProcessID`, `ICache[8192]`, `ICacheTags[256]`, `ICacheCount[64]` | | no |

Byte layout: [savestate-format.md](savestate-format.md). Load recomputes TCM settings and all PU regions (`CP15.cpp:76-103`). The instruction cache arrays are dead: `ICacheLookup` is never called (`CP15.cpp:805` is commented out). `TraceProcessID` is not saved, so a state load keeps the current value.

### Behaviour

Reset (`CP15.cpp:42-74`): control 0x2078, `TraceProcessID` 0, TCM cleared, `ITCMSize` 0, `DTCMBase` 0xFFFFFFFF, mask 0, PU registers 0.

`CP15Write` (`CP15.cpp:442-678`), id = `CRn<<8 | CRm<<4 | op2` (op1 ignored):

| Id | Effect |
|---|---|
| 0x100 | `val &= 0x000FF085` into control; update DTCM, ITCM; redo PU if bits 0x1005 changed; `ExceptionBase` = bit 13 ? 0xFFFF0000 : 0 |
| 0x200, 0x201, 0x300 | data cacheable, code cacheable, write buffer; re-apply changed regions only |
| 0x500-0x503 | permissions (0x500/0x501 expand 2-bit fields to 4-bit) |
| 0x6n0, 0x6n1 (n = 0-7) | region registers; rebuild all |
| 0x704, 0x782 | halt (wait for interrupt) |
| 0x750-0x752, 0x761, 0x762, 0x7A1, 0x7A2 | cache ops with no observable effect |
| 0x910 | `DTCMSetting = val & 0xFFFFF03E` |
| 0x911 | `ITCMSetting = val & 0x3E` |
| 0xD01 | `TraceProcessID` |

`CP15Read` (`CP15.cpp:680-778`): 0x000 and 0x003-0x007 give 0x41059461, 0x001 gives 0x0F0D2112, 0x002 gives `(6<<6)|(5<<18)`, stored registers read back, anything else 0.

TCM (`CP15.cpp:106-147`):

- DTCM, control bit 16: `size = 0x200 << ((setting >> 1) & 0x1F)`, at least 0x1000; `mask = 0xFFFFF000 & ~(size - 1)`; `base = setting & mask`. Disabled: base 0xFFFFFFFF, mask 0, which matches nothing. A size field of 23 or more shifts past 32 bits; on x86 the result truncates to 0 and becomes 0x1000 (inferred; undefined in C++).
- ITCM, control bit 18: `ITCMSize = 0x200 << field` (0 when disabled). Always based at 0.
- Load mode (bits 17, 19) is never examined.

PU regions (`CP15.cpp:152-296`):

- PU off (control bit 0 clear): every page is `0x07`, plus `0x30` if bit 2 and `0x40` if bit 12.
- PU on: pages start at 0; regions 0-7 are applied in order, higher wins. Region: skip unless enabled; size in 4 KiB pages `1 << max(((rgn >> 1) & 0x1F) - 11, 0)`; base aligned down to the size.
- Map bits: 0x01 read, 0x02 write, 0x04 execute, 0x10 data cached (needs control bit 2), 0x20 write buffer (only with 0x10), 0x40 code cached (needs bit 12). Permission encodings: data 1 = priv RW, 2 = priv RW user R, 3 = both RW, 5 = priv R, 6 = both R; code 1, 5 = priv, 2, 3, 6 = both. Others grant nothing.
- Quirk: writes to 0x200, 0x201, 0x300 and 0x500-0x503 re-apply only the regions whose bits changed, so a low region can overwrite a higher one until all regions are applied again (a region write, a control write that changes bit 0, 2 or 12, or a load).

`UpdateRegionTimings` (`CP15.cpp:298-327`), per 4 KiB page, from the current map (`B = NDS.ARM9MemTimings[page >> 2]`):

| Index | Uncached | Cached |
|---|---|---|
| 0 code | `B[2] << 1` | 0xFF marker |
| 1 data 8/16 | `B[0] << 1` | 3 |
| 2 data 32 nonseq | `B[2] << 1` | 3 |
| 3 data 32 seq | `B[3] << 1` | 1 |

Stored as u8. Cached values are not shifted.

## 9. Bus timing tables

### State

`u8 ARM9MemTimings[0x40000][8]` (16 KiB granularity, 2 MiB), `u32 ARM9Regions[0x40000]`, `u8 ARM7MemTimings[0x20000][4]` (32 KiB, 512 KiB), `u32 ARM7Regions[0x20000]` (`NDS.h:266-269`). All derived. Region values are bit flags (`NDS.h:197-219`) that DMA tests with `&`.

### Behaviour

`SetARM9RegionTimings(start, end, region, width, N, S)` (`NDS.cpp:145-185`): `N32 = width==16 ? N+S : N`, `S32 = width==16 ? 2S : S`, `cpuN = region == main RAM ? 0 : 3`. Entries 0-3 (CPU) are `N+cpuN, S, N32+cpuN, S32`; entries 4-7 (DMA) are `N, S, N32, S32`. `SetARM7RegionTimings` (`187-216`): `N, S, N32, S32` for both CPU and DMA.

`InitTimings` (`NDS.cpp:243-278`), as `(width, N, S)`:

| Region | ARM9 | ARM7 |
|---|---|---|
| everything else | 32,1,1 | 32,1,1 |
| BIOS | 0xFFFF0000: 32,1,1 | 0-0x10000: 32,1,1 |
| main RAM 0x02 | 16,8,1 | 16,8,1 |
| WRAM 0x03, IO 0x04 | 32,1,1 | 32,1,1 (IO to 0x047FFFFF) |
| palette 0x05 | 16,1,1 | |
| VRAM 0x06 | 16,1,1 | 16,1,1 |
| OAM 0x07 | 32,1,1 | |

Resulting ARM9 CPU values for uncached pages, in ARM9 clocks, `code / data16 / data32 / data32seq`: main RAM 18/16/18/4; WRAM and IO 8/8/8/2; VRAM and palette 10/8/10/4.

Wifi (`NDS.cpp:1336-1359`): with `POWCNT2` bit 1, `n = {10,8,6,18}`; 0x04800000: `(16, n[w&3], w&4 ? 4 : 6)`; 0x04808000: `(16, n[(w>>3)&3], w&0x20 ? 4 : 10)`; else `(32,1,1)`. `WIFIWAITCNT` recomputes only on change.

GBA slot (`NDS.cpp:1361-1398`): the CPU owning the slot (`EXMEMCNT` bit 7) uses its own wait bits: `ramN = n[c&3]`, `romN = n[(c>>2)&3]`, `romS = c&0x10 ? 4 : 6`; ROM 0x08-0x09 `(16, romN, romS)`, RAM 0x0A `(8, ramN, ramN)`; the other CPU sees `(32,1,1)`. ARM9 values change `MemTimings` immediately via `UpdateRegionTimings`, but not `RegionCodeCycles`.

## 10. Memory map

### State

Main RAM (16 MiB buffer, mask 0x3FFFFF on DS), shared WRAM 32 KiB, ARM7 WRAM 64 KiB, `u8 WRAMCnt`, two `MemRegion`s for the shared WRAM views, ARM9 BIOS 4 KiB, ARM7 BIOS 16 KiB, `u16 ARM7BIOSProt`, `u16 ExMemCnt[2]`. The savestate writes the full 16 MiB of main RAM.

### Accessors (`NDS.cpp:1976-2797`)

All 16- and 32-bit bus functions clear the low address bits first. ITCM and DTCM are not in this path, so DMA cannot see them.

ARM9:

- `(addr & 0xFFFFF000) == 0xFFFF0000`: BIOS, that 4 KiB page only.
- else by `addr & 0xFF000000`: 02 main RAM; 03 shared WRAM view or 0; 04 IO; 05 palette, 07 OAM, each gated by `POWCNT1` bit 1 or bit 9 (chosen by `addr & 0x400`), else 0; 06 VRAM by `addr & 0x00E00000` (A-BG, B-BG, A-OBJ, B-OBJ, else LCDC), with a `SyncVRAM_*` call before the access; 08/09 GBA ROM, 0A GBA SRAM, both 0 if `EXMEMCNT` bit 7; anything else 0.
- Writes: 8-bit writes to 05, 06, 07, 08, 09 are dropped (`NDS.cpp:2179-2182`). Unmapped writes are dropped.

ARM7:

- `addr < 0x4000`: all ones if `ARM7.R[15] >= 0x4000`, or if `addr < ARM7BIOSProt <= R15`. Else BIOS. `R15` is the pipeline value, and this also applies to DMA.
- else by `addr & 0xFF800000`: 02000000/02800000 main RAM; 03000000 shared WRAM view, or ARM7 WRAM if none; 03800000 ARM7 WRAM; 04000000 IO; 04800000 wifi below 0x04810000 (0 if `POWCNT2` bit 1 clear, 8-bit writes ignored); 06000000/06800000 VRAM; 08000000-09800000 GBA ROM and 0A000000/0A800000 SRAM if `EXMEMCNT` bit 7; else 0.

`MapSharedWRAM` (`NDS.cpp:1294-1333`):

| `WRAMCNT & 3` | ARM9 | ARM7 |
|---|---|---|
| 0 | all 32 KiB | none |
| 1 | upper 16 KiB | lower 16 KiB |
| 2 | lower 16 KiB | upper 16 KiB |
| 3 | none | all 32 KiB |

The whole byte is stored and read back. It returns early if unchanged. Savestate load reads `WRAMCnt` and then calls `MapSharedWRAM(WRAMCnt)`, which therefore does nothing: the mapping in force before the load stays (`NDS.cpp:725-733,1296`). The reference harness direct-boots before loading, which maps mode 3, and all 123 sample states have `WRAMCNT` 3, so there the stale mapping only matters for states with other values. Section order and the other values a load leaves stale: [savestate-format.md](savestate-format.md).

## 11. IO registers

### State owned here

`PowerControl9` u16, `PowerControl7` u16, `WifiWaitCnt` u16, `PostFlag9/7` u8, `RCnt` u16, `KeyInput` u32 (not saved), `KeyCnt[2]` u16, `DMA9Fill[4]` u32, plus the IRQ, IPC, DIV/SQRT, timer and DMA registers above.

### Behaviour

Six switch functions per CPU: `ARM9IORead8/16/32` (`NDS.cpp:2812-3150`), `ARM9IOWrite8/16/32` (`3153-3636`), and the ARM7 set (`3639-4220`). Each width is coded separately. A register handled at one width is often missing at another, and a missing case is not synthesised from the others: it reads 0 or drops the write. The port should generate its IO tables from these switches, case by case.

Cases that affect emulation:

| Register | Behaviour |
|---|---|
| `KEYINPUT` | ARM9 reads clear `LagFrameFlag`; ARM7 reads do not |
| `0x040000E0-EC` | `DMA9Fill`, plain storage |
| `WRAMCNT` | via `MapSharedWRAM`; also the top byte of the 16/32-bit `VRAMCNT` writes (`NDS.cpp:3240,3408,3564`) |
| `EXMEMCNT` (`NDS.cpp:1251-1292`) | ARM9 writes bits 0x88FF, bits 13-14 fixed; ARM7 copy is `(arm9 & 0xFF80) \| (arm7 & 0x7F)`; ARM7 writes only its low 7 bits |
| `POWCNT1` | `val & 0x820F` |
| `POWCNT2` (ARM7) | `val & 3`; sets SPU and wifi power; a change of bit 1 recomputes wifi timings (`NDS.cpp:4069-4077`) |
| `POSTFLG` | ARM9: `val & 3`, bit 0 sticky. ARM7: bit 0 only, sticky, writable only while `ARM7.R[15] < 0x4000` |
| `0x04000308` | ARM7 BIOS protect, write once, `val & 0xFFFE` |
| `WIFIWAITCNT` | only while `POWCNT2` bit 1 |

Debug-only ids at 0x04FFFAxx (emulator id, clock counter, message output) and the two hooks that watch for a `MOV r12, r12` debug sequence (`ARMInterpreter_ALU.cpp:683-698,1557-1566`) change no emulated state, with one exception: a message containing `%lastclks%` or `%zeroclks%` rewrites `LastSysClockCycles`, which is saved (`NDS.cpp:1524-1550,1553`).

2D, 3D, sound, cart, SPI, RTC and wifi ranges are forwarded to their owners.

## 12. IPC

### State

`u16 IPCSync9, IPCSync7, IPCFIFOCnt9, IPCFIFOCnt7`; two `FIFO<u32,16>`, each `u32 Entries[16]; u32 NumOccupied, ReadPos, WritePos`. All saved (`FIFO.h:40-48`).

### Behaviour (ARM9 side; ARM7 mirrors it)

- Sync write (`NDS.cpp:3318-3327`): other side's bits 0-3 = own written bits 8-11; own `= (own & 0xB0FF) | (val & 0x4F00)`; if `val & 0x2000` and the other has bit 14, raise IPC sync on it. An 8-bit write exists only at 0x04000181 and does the same with the byte as bits 8-15 (`NDS.cpp:3184-3194`).
- FIFO control write (`NDS.cpp:3329-3339`), in order: bit 3 clears own send FIFO; rising bit 2 with send empty raises send-done; rising bit 10 with receive nonempty raises receive; bit 14 acknowledges the error; then `cnt = (val & 0x8404) | (cnt & 0x4000)`.
- Control reads OR in status bits: send empty 0x0001 and full 0x0002, receive empty 0x0100 and full 0x0200.
- Send, 0x04000188 (`NDS.cpp:3507-3520`): only if enabled; if full set error; else write, and if the peer has bit 10 and the FIFO was empty, raise receive on the peer. 8- and 16-bit writes replicate the value into 32 bits (`3342`).
- Receive, 0x04100000 (`NDS.cpp:3099-3118`): disabled returns `Peek`. Enabled and empty sets error and returns `Peek`. Else `Read`; if now empty and the sender has bit 2, raise send-done on the sender.
- `Peek` is `Entries[ReadPos]` (`FIFO.h:79-82`), which after draining is the oldest stale slot, not the last word read.
- `Clear` resets the indices and zeroes only `Entries[0]` (`FIFO.h:31-37`); other slots keep old data and are saved.

## 13. DIV and SQRT

### State

`u16 DivCnt, SqrtCnt` (saved); `u32 DivNumerator[2], DivDenominator[2], DivQuotient[2], DivRemainder[2], SqrtVal[2], SqrtRes` (not saved, not cleared by reset).

### Behaviour

- Writing a control register (16- or 32-bit) stores the low 16 bits and starts. Writing any operand word (32-bit) restarts. 16-bit operand writes and 8-bit writes to these registers have no case and are ignored. ARM9 only.
- Start: cancel any pending event, set busy 0x8000, schedule (`NDS.cpp:1869-1875,1917-1922`). Results keep their old values until the event.
- `DivDone` (`NDS.cpp:1791-1867`) clears 0xC000, then by mode (`DivCnt & 3`; 3 acts as 1):

| Mode | Operands | den = 0 | overflow | normal |
|---|---|---|---|---|
| 0 | s32 / s32 | quotient low = `num<0 ? 1 : -1`, high = `num<0 ? -1 : 0`; remainder = `(s64)num` | `INT_MIN / -1`: quotient = 0x0000000080000000, remainder not written | C truncating division, both sign-extended to 64 bits |
| 1, 3 | s64 / s32 | quotient = `num<0 ? 1 : -1`, remainder = num | quotient = `INT64_MIN`, remainder 0 | truncating |
| 2 | s64 / s64 | as above | as above | truncating |

- Then error bit 0x4000 is set if both denominator words are 0, even in modes that use only 32 bits.
- `SqrtDone` (`NDS.cpp:1877-1915`): bit 0 picks 64-bit or 32-bit input. With `u64 val` the input, `u64 rem = 0` and `u32 res = 0`, `n = 32` and `top = 62` (64-bit) or `n = 16` and `top = 30` (32-bit), repeat `n` times: `rem = (rem << 2) + ((val >> top) & 3); val <<= 2; res <<= 1; prod = (u32)((res << 1) + 1); if (rem >= prod) { rem -= prod; res++; }`. It also clears the busy bit. In the 64-bit case the last step overflows `prod` whenever the first 31 result bits are at least 2^30, that is for inputs of 2^62 and above. The result is then often one too large: input 0x4000000000003039 gives 0x80000001 instead of 0x80000000, and 0xC000000000000000 gives 0xDDB3D743 instead of 0xDDB3D742. 32-bit inputs and inputs below 2^62 are unaffected. Checked with a small program: 2 million random 64-bit values differ only above 2^62.

The port reproduces both. The corrected behaviour (64-bit `prod`; remainder 0 on 32-bit overflow) is an option that is off by default. That hardware leaves remainder 0 is inferred from the 64-bit cases here, not checked on hardware.

Savestates: a state saved while a unit is busy completes after load using whatever operands are in memory. The comparison harness zeroes them at start (`tools/refcore/src/peek.h`).

## 14. DMA

### State, 8 channels

`u32 SrcAddr, DstAddr, Cnt, StartMode, CurSrcAddr, CurDstAddr, RemCount, IterCount; s32 SrcAddrInc, DstAddrInc; u32 Running; bool InProgress, IsGXFIFODMA; u32 MRAMBurstCount; bool Executing, Stall; u8 MRAMBurstTable[256]` (`DMA.h:76-103`). All saved, the table by value (`DMA.cpp:87-113`; layout in [savestate-format.md](savestate-format.md)). `CountMask` is unused. `Reset` does not clear `IsGXFIFODMA` (`DMA.cpp:64-85`), so after a second reset the old value is saved. `IsGXFIFODMA` is written but not read in this core.

### Interface

- `WriteCnt` from IO; `CheckDMAs(cpu, mode)` from GPU (0x01 VBlank, 0x02 HBlank, 0x03 start of line, 0x04 display FIFO, 0x07 GXFIFO, ARM7 0x11 VBlank) and cart (0x05, 0x12); `StopDMAs` from GPU. Channels are tried 0 to 3 (`NDS.cpp:1771-1789`).
- `CheckDMAs` starts a channel only if its mode matches and `Cnt` bit 31 is set. `StopDMAs` clears bit 31 of matching channels: mode 0x03 at `VCount` 194 and mode 0x04 at 192. HBlank triggers only for `VCount < 192`, start of line for `2 <= VCount < 194` (`GPU.cpp:1161,1254-1297`).
- `Start` calls `StopCPU`. `Run`, called from the main loop, calls the bus functions, `SetIRQ`, `ResumeCPU` and `CheckDMA`/`CheckFIFODMA`.

### Behaviour

- `WriteCnt` (`DMA.cpp:115-156`): acts only on a 0 to 1 edge of bit 31: latch addresses; increments (0: +1, 1: -1, 2: 0, 3: +1) for destination bits 21-22 and source bits 23-24; `StartMode = (Cnt>>27)&7` (ARM9) or `((Cnt>>28)&3) | 0x10` (ARM7). `(StartMode & 7) == 0` starts now. On the same edge, modes 0x05 and 0x12 call the cart's `CheckDMA` and mode 0x07 calls `CheckFIFODMA`, either of which may start the channel at once. Modes 0x06 and 0x13 only log. Source and destination registers are stored unmasked and never aligned here.
- `Start` (`DMA.cpp:158-199`): ignored if running. If not `InProgress`, `RemCount` = count (21, 14 or 16 bits), 0 meaning the maximum. `IterCount = RemCount`, capped at 112 for GXFIFO. Source reload if bits 23-24 are 3 (and likewise destination if 21-22 are 3) on every start. Then `IsGXFIFODMA` = ARM9 and `CurSrcAddr >> 24 == 2` and `CurDstAddr == 0x04000400` and destination increment 0; `Running = 2`, table = dummy, `InProgress = true`, `StopCPU`.
- `Run9` / `Run7` (`DMA.cpp:555-702`): return if the CPU's timestamp is at or past its target. `burststart = (Running == 2)`. Per unit: add the unit time (ARM9: `<< 1`), then read and write, then step addresses and counts; stop when `IterCount` is 0, `Stall` is set, or the target is reached. Timing is charged before the access. Clearing `Cnt` bit 31 does not stop a running transfer.
- After the loop, `Executing` and `Stall` are cleared (`Stall` is only ever set while `Executing`). If `RemCount != 0` and `IterCount == 0` (end of a GXFIFO chunk): go idle, resume the CPU, and on the ARM9 re-check GXFIFO; `InProgress` stays set, so disabling and re-enabling the channel now keeps the old `RemCount`. If `RemCount == 0`: clear enable unless repeat (bit 25), IRQ if bit 30, idle, resume, re-check the cart (modes 0x05/0x12). Finishing does not restart a transfer by itself, but the GXFIFO or cart re-check can, at once.
- All channels of one CPU run in one `RunFrame` pass, in order, sharing the time budget. There is no priority preemption beyond that order: a lower-numbered channel started while a higher one is mid-transfer runs first on the next pass.
- While any channel of a CPU is running, that CPU does not execute, even from TCM.

### Unit times (`DMA.cpp:201-553`)

Index ARM9 tables with `addr >> 14`, entries 4/5 (16-bit N, S) or 6/7 (32-bit). ARM7 with `addr >> 15`, entries 0/1 or 2/3. The `src & 0x1F` tests use the unaligned address. Cases, in order:

| Case | 16-bit | 32-bit |
|---|---|---|
| main RAM to main RAM | 16 | 18 |
| from main RAM, source incrementing | burst table | burst table |
| from main RAM, fixed or decrementing | `(src & 0x1F)==0x1E ? 7 : 8` + dst N or S | `(src & 0x1F)==0x1C ? (dstN==2 ? 7 : 8) : 9` + dst N or S |
| to main RAM, destination incrementing | burst table | burst table |
| to main RAM, otherwise | src N or S + 7 | src N or S + 8 |
| same region flag (`src & dst`) | src N + dst N + 1 | same |
| otherwise | N+N on burst start, else S+S | same |

Burst tables: reload at index 0 on burst start or when the next entry is 0, then return `table[count++]`. Which table (`DMA_Timings.cpp:46-241`):

| Direction | Condition | Table |
|---|---|---|
| read, 16 | peer is GBA ROM (ARM7: or wifi) | `MRAMRead16Bursts[dst S == 4 ? 1 : 2]`, else `[0]` |
| write, 16 | source is GBA ROM (or wifi) | `MRAMWrite16Bursts[src S == 4 ? 1 : 2]`, else `[0]` |
| read, 32 | peer GBA/wifi: `[dst S == 8 ? 2 : 3]` | else `MRAMRead32Bursts[dst N == 2 ? 0 : 1]` |
| write, 32 | source GBA/wifi: `[src S == 8 ? 2 : 3]` | else `MRAMWrite32Bursts[src N == 2 ? 0 : 1]` |

Copy the tables byte for byte; they are arrays of 256 with trailing zeros.

## 15. Instruction set

### Decode

`ARMInstrTable[4096]` indexed by bits 27-20 and 7-4; `THUMBInstrTable[1024]` by bits 15-6 (`ARM_InstrTable.h:19,1588`). There are 348 ARM and 62 Thumb handlers. I compared every entry against a decoder written from the encoding rules. The Thumb table matches. The ARM table differs only here:

- Index 0x03A (`ARM_InstrTable.h:42`): `EORS`, register, `LSR #imm` with an odd amount maps to `A_EOR_REG_ROR_IMM_S`. Copy this.
- Index 0x1A0 is `A_MOV_REG_LSL_IMM_DBG` (debug hook, same result as `MOV`).
- Post-indexed halfword/doubleword forms with W set are undefined instructions.

Unused encodings, coprocessor data transfers and CDP are undefined instructions. Should-be-zero fields are not checked.

### Operands

| Form | Value | Shifter carry (logical `S` ops) |
|---|---|---|
| `IMM` | `ROR(imm8, (i>>7) & 0x1E)` | bit 31 if rotation nonzero, else unchanged |
| `LSL #s` | `x << s` | bit 32-s; unchanged if s=0 |
| `LSR #s` | s=0 means 32: 0 | bit s-1; s=0: bit 31 |
| `ASR #s` | s=0 means 32: sign fill | bit s-1; s=0: bit 31 |
| `ROR #s` | s=0 means RRX with C | bit s-1; RRX: bit 0 |
| `LSL/LSR Rs` | `s = Rs & 0xFF`; s>31 gives 0 | s=0 unchanged; s=32: bit 0 (LSL) or bit 31 (LSR); s>32: 0 |
| `ASR Rs` | s>31 sign fill | s=0 unchanged; s>31: bit 31; else bit s-1 |
| `ROR Rs` | `ROR(x, s & 31)` | if s>0: `x & (1 << (s-1))`. For s>32 this is undefined C++; use `(s-1) & 31` (inferred x86 result) |

(`ARMInterpreter_ALU.cpp:62-171`.) In register-shift forms `Rm = 15` reads as `R15+4`; `Rs = 15` and `Rn = 15` are not adjusted.

### ARM handler templates

Cycle letters are the calls of section 7. "Refill" means `JumpTo`'s own charge.

| Template | Handlers | Count | Flags | Cycles |
|---|---|---|---|---|
| `A_{AND,EOR,ORR,MOV,BIC,MVN}_{form}` | 9 forms: `IMM`, `REG_{LSL,LSR,ASR,ROR}_{IMM,REG}` | 54 | none | `_REG` shift: CI(1); else C |
| same with `_S` | | 54 | N Z, C from shifter | same |
| `A_{SUB,RSB,ADD,ADC,SBC,RSC}_{form}` | 9 forms | 54 | none | same |
| same with `_S` | | 54 | N Z C V | same |
| `A_{TST,TEQ}_{form}` | 9 forms | 18 | N Z, C shifter | same |
| `A_{CMP,CMN}_{form}` | 9 forms | 18 | N Z C V | same |
| `A_MOV_REG_LSL_IMM_DBG` | | 1 | as `MOV` | C |
| `A_MUL`, `A_MLA` | | 2 | `S`: N Z; ARM7 also C=0 | CI(m) |
| `A_{U,S}MULL`, `A_{U,S}MLAL` | | 4 | as above, Z over 64 bits, N = bit 63 | CI(m) |
| `A_SMLAxy`, `A_SMLAWy` | | 2 | Q on accumulate overflow | C |
| `A_SMULxy`, `A_SMULWy` | | 2 | none | C |
| `A_SMLALxy` | | 1 | none | CI(1) |
| `A_CLZ` | | 1 | none | C |
| `A_{QADD,QSUB,QDADD,QDSUB}` | | 4 | Q on saturation | C |
| `A_MRS` | | 1 | none | C |
| `A_MSR_{IMM,REG}` | | 2 | written fields | C |
| `A_MCR`, `A_MRC` | | 2 | none | CI(2), CI(3) |
| `A_SVC`, `A_UNK` | | 2 | mode change | refill only |
| `A_{STR,STRB}_{addr}` | 10 modes: `IMM`, `REG_{LSL,LSR,ASR,ROR}`, `POST_IMM`, `POST_REG_{LSL,LSR,ASR,ROR}` | 20 | none | CD |
| `A_{LDR,LDRB}_{addr}` | 10 modes | 20 | none | CDI, plus refill if `LDR` loads R15 |
| `A_{STRH,STRD}_{addr}` | 4 modes: `IMM`, `REG`, `POST_IMM`, `POST_REG` | 8 | none | CD |
| `A_{LDRH,LDRSB,LDRSH,LDRD}_{addr}` | 4 modes | 16 | none | CDI |
| `A_SWP`, `A_SWPB` | | 2 | none | CDI |
| `A_LDM`, `A_STM` | | 2 | `LDM ^` with R15 restores CPSR | CDI, CD |
| `A_B`, `A_BL`, `A_BX`, `A_BLX_REG` | | 4 | T from target | refill only |

Total 348. `BLX imm` is dispatched outside the table.

ALU details (`ARMInterpreter_ALU.cpp:173-760`):

- The cycle call comes before the register write or jump.
- `rd = 15`: non-`S` does `JumpTo(res & ~1)` (no interworking); `S` does `JumpTo(res, true)`, which restores CPSR. Test ops with `rd = 15` do nothing special.
- Carry: add `C = (0xFFFFFFFF - a) < b`; subtract `C = a >= b`. `ADC`: `C = carry(a,b) | carry(a+b, c)`. `SBC`/`RSC`: `C = (a>=b) & ((a-b) >= !C_in)`. `RSB` and `RSC` swap `a` and `b`. V follows the usual signed overflow of the three-operand result. Arithmetic ops never take C from the shifter, so `ADC`/`SBC`/`RSC` (and `RRX`) see the incoming C.

Multiply timing `m` (`ARMInterpreter_ALU.cpp:762-945`):

- ARM9: 1, or 3 with `S`, for all six.
- ARM7: by `Rs`. `k` = 1 if bits 31-8 are all 0 (or all 1 for signed forms and `MUL`/`MLA`), 2 if bits 31-16, 3 if bits 31-24, else 4. `MUL`: `k`. `MLA`, long forms: `k+1`. `UMULL`/`UMLAL` test zeros only.

`rd = 15` in multiplies and DSP ops writes `R15` with no jump.

DSP ops (`ARMInterpreter_ALU.cpp:947-1161`):

- On the ARM7, `SMLAxy`, `SMLAWy`, `SMULxy`, `SMULWy`, `SMLALxy` return with no cycle call. `CLZ` and the `Q*` ops are undefined instructions there.
- `SMLAWy`/`SMULWy`: `(s64)(s32)Rm * (s16)Rs >> 16`, truncated to u32.
- `QADD/QSUB`: on overflow the result is `res<0 ? 0x7FFFFFFF : 0x80000000`, Q set.
- `QDADD/QDSUB`: double `Rn` with saturation (sets Q), then add or subtract from `Rm` with saturation.

PSR and coprocessor (`ARMInterpreter.cpp:74-263`):

- `MSR`: SPSR form in user or system does only C. Field mask from bits 16-19; for CPSR, bit 5 (T) cannot be written; in user mode only the top three bytes. `val |= 0x10`. CPSR writes switch banks.
- `MRS` of SPSR in user or system returns CPSR.
- `MCR` and `MRC` in user mode are undefined. ARM9 p15 goes to CP15; ARM7 p14 does nothing; others are undefined. `A_MCR` charges CI(2) and `A_MRC` CI(3).
- `MRC` to `rd = 15` writes `R15` with no jump or flag update.

### ARM load and store (`ARMInterpreter_LoadStore.cpp`)

- Offset: imm12 or shifted register (`LSR #0` = 0, `ASR #0` = sign, `ROR #0` = RRX), U selects sign. Pre-indexed forms write back if W; post-indexed always.
- `STR` of R15 stores `R15+4`. `STRB`, `STRH` and `STRD` do not add 4.
- Post-indexed forms with W (`LDRT`, `STRT`) run the plain post-indexed handler: no user-mode permission check. Writeback to `rn = 15` sets `R15` without a jump.
- `LDR`: rotate right by `8 * (addr & 3)`. Order: read, write back, cycle call, then `rd` write or jump. Loaded value beats writeback. ARM9 interworks on R15; ARM7 clears bit 0 first.
- `LDRB`: same order, `rd = 15` writes `R15` without a jump.
- `LDRH/LDRSB/LDRSH` (lines 280-324): writeback first, then load directly into `R[rd]`, then sign-extend `R[rd]`. Address aligned for halfwords on both CPUs; no rotation. `rd = 15` writes `R15` without a jump.
- `LDRD/STRD` (240-278): ARM7 returns with no cycle call. Writeback before the transfer, so a stored base is the new one. Odd `rd` is decremented. `LDRD r14` writes `R15` without a jump.
- `SWP` (361-389): latch base and `Rm` first; read, `Rd` = rotated value, write `Rm` to base; `DataCycles` = read + write. `SWPB` reads straight into `R[rd]`.
- Aborts: see below.

### `LDM` (`ARMInterpreter_LoadStore.cpp:393-467`)

1. `base = R[rn]`. If U is clear: `base -= 4n`, `wbbase = base`, and the pre-index bit is inverted.
2. If S and R15 is not in the list: switch to the user bank (phony).
3. Registers 0-14 in order: first access `DataRead32`, later `DataRead32S`. Then R15 into a local (ARM7 clears bit 0).
4. Writeback if W: up: `wbbase = base`. If `rn` is in the list: ARM9 writes back only if it is the only register or not the highest; ARM7 never. The write goes to whichever bank is current.
5. Restore the bank. Then `JumpTo(pc, S)` if R15.
6. CDI, after the jump, so it uses the target's code cost, T bit and `R15`.

Low address bits survive into the writeback value. An empty list transfers nothing and leaves `rn` as computed (base ± 0); the CDI uses the previous instruction's `DataCycles` and `DataRegion`.

### `STM` (`ARMInterpreter_LoadStore.cpp:469-528`)

1. `oldbase = R[rn]`. If U is clear: `base -= 4n`, write `R[rn] = base` now if W, invert pre-index.
2. If S: note whether `rn` is banked (FIQ 8-14, other exception modes 13-14), then switch to the user bank.
3. For each register: for `rn` itself when not banked: ARM9, or `rn` lowest in the list, stores `oldbase`; else stores the current slot address `base` (even without W). R15 stores `R15` with no +4.
4. Restore bank; if up and W, `R[rn] = base`. CD.

Only the first access checks protection (see below).

### Data aborts

`DataAbort` switches to abort mode and refills from the vector inside the access; then the handler carries on.

- `LDR`, `LDRB` and `SWP` (not `SWPB`) write an uninitialised local into `rd` after the switch (undefined C++; the port must pick a value and note it). `POP` with only R15 in the list likewise jumps to an uninitialised value; `LDM` starts its `pc` at 0. Forms that load directly into `R[rd]` leave it alone, though `LDRSB/LDRSH` sign-extend the old value.
- Base writeback still happens. `LDRH/LDRSB/LDRSH/LDRD/STRD`, a down `STM` and `PUSH` write the base before the access, so the faulting mode gets it. `LDR/LDRB/STR/STRB/STRH`, `LDM`, an up `STM` and `POP` write it afterwards: a banked base lands in the abort-mode register. Post-indexed forms written afterwards add the offset to whatever `R[rn]` is then.
- Loads into R15 (`LDR`, `LDM`, `POP`) still jump, which overrides the vector.
- The closing `AddCycles_*` reads the new `R15`, code cost and T bit, and whatever `DataCycles` and `DataRegion` hold.
- `LDM`, `STM`, `LDRD`, `STRD` and the Thumb multiple transfers check permission on the first access only; the rest go ahead, from and into abort-mode registers. `SWP` checks both accesses, so it can abort twice, the second time saving the abort-mode CPSR.
- An abort while `LDM ^` or `STM ^` has the user bank mapped leaves the banks mixed, because the abort's mode switch assumes the bank of the CPSR mode is mapped. Replaying the same swaps reproduces it.

### Branches (`ARMInterpreter_Branch.cpp`)

None of them call `AddCycles_*` when taken: the cost is the refill. `B`: `R15 + ((s32)(i << 8) >> 6)`. `BL`: `R14 = R15 - 4`. `BLX imm`: offset +2 if bit 24, `R14 = R15 - 4`, target bit 0 set. `BX`: `JumpTo(Rm)`. `BLX reg`: read `Rm`, jump, then write `R14`.

### Thumb

| Template | Handlers | Flags | Cycles |
|---|---|---|---|
| shift by imm | `T_{LSL,LSR,ASR}_IMM` | N Z C (`LSL #0` keeps C) | C |
| add/sub 3-operand | `T_{ADD,SUB}_{REG_,IMM_}` | N Z C V | C |
| imm8 | `T_MOV_IMM` / `T_{CMP,ADD,SUB}_IMM` | N Z / N Z C V | C |
| logical | `T_{AND,EOR,ORR,BIC,MVN_REG,TST}_REG` | N Z | C |
| arithmetic | `T_{ADC,SBC,NEG,CMP,CMN}_REG` | N Z C V | C |
| shift by register | `T_{LSL,LSR,ASR,ROR}_REG` | N Z C | CI(1) |
| multiply | `T_MUL_REG` (`ALU.cpp:1454-1477`) | N Z; ARM7 C=0 | ARM9 CI(3); ARM7 CI(k), k from the old `Rd`: top byte nonzero 4, next 3, next 2, else 1 (zeros only) |
| high registers | `T_ADD_HIREG`, `T_CMP_HIREG`, `T_MOV_HIREG` | CMP: N Z C V | C, then jump if `rd = 15` (`result \| 1`) |
| address | `T_ADD_PCREL` (`(R15 & ~2) + imm8*4`), `T_ADD_SPREL`, `T_ADD_SP` (bit 7 sign) | none | C |
| literal load | `T_LDR_PCREL`: `(R15 & ~2) + imm8*4`, no rotate | none | CDI |
| register offset | `T_STR_REG`, `T_STRB_REG`, `T_STRH_REG` / `T_LDR_REG` (rotates), `T_LDRB_REG`, `T_LDRH_REG`, `T_LDRSB_REG`, `T_LDRSH_REG` | none | CD / CDI |
| imm offset | `T_STR_IMM`, `T_LDR_IMM` (rotates) `(i>>4)&0x7C`; `T_STRB_IMM`, `T_LDRB_IMM` `(i>>6)&0x1F`; `T_STRH_IMM`, `T_LDRH_IMM` `(i>>5)&0x3E` | none | CD / CDI |
| SP relative | `T_STR_SPREL`, `T_LDR_SPREL` (no rotate) `(i<<2)&0x3FC` | none | CD / CDI |
| `T_PUSH` (694-721) | `R13` updated before the stores; r0-7 then LR | none | CD |
| `T_POP` (723-751) | r0-7, then PC (ARM7 forces bit 0), `R13` written after | T | CDI after the jump |
| `T_STMIA`, `T_LDMIA` (753-794) | `STMIA` always writes back and stores the original base; `LDMIA` writes back only if the base is not listed | none | CD, CDI |
| `T_BCOND` | taken: `R15 + ((s32)(i << 24) >> 23) + 1` | | taken refill, else C |
| `T_B` | `R15 + ((s32)((i & 0x7FF) << 21) >> 20) + 1` | | refill |
| `T_BX`, `T_BLX_REG` | `BLX`: `R14 = R15 - 1` written after the jump; ARM7 logs and does nothing, no cycles | T | refill |
| `T_BL_LONG_1` | `R14 = R15 + ((s32)((i & 0x7FF) << 21) >> 9)` | | C |
| `T_BL_LONG_2` | `pc = R14 + ((i & 0x7FF) << 1)`, `R14 = (R15-2) \| 1`; on ARM7 or with bit 12, `pc \|= 1`; else (`BLX`) undefined if bit 0 set, `pc &= ~1` | T | refill |
| `T_SVC`, `T_UNK` | | mode | refill |

Total 62. Empty lists in `PUSH`, `POP`, `STMIA`, `LDMIA` use stale `DataCycles`.

## 16. Known differences from hardware to copy

See also [hardware-tests.md](../research/hardware-tests.md).

| Difference | Where |
|---|---|
| No ARM9 interlocks; `MRS`/`MSR` cost 1; long multiplies 2/4 | `ARMInterpreter.cpp:124,177,205`; `ALU.cpp:837-848` |
| No cache contents; cacheable costs a fixed 3 | `CP15.cpp:38-39` |
| TCM load mode ignored | `CP15.cpp:106-147` |
| No DMA start delay; nonsequential handling marked TODO; CPU stopped during DMA | `DMA.cpp:48-50,190` |
| `LDM` empty list leaves the base | `LoadStore.cpp:393-467` |
| ARM7 odd-address `LDRH`/`LDRSH` | `ARM.cpp:1131` |
| Empty IPC receive returns the slot at the read pointer | `NDS.cpp:3106` |
| GXFIFO stall does not stop the storing CPU at once | `NDS.cpp:1487-1506` |
| ARM7 main RAM write parallelism capped, TODO | `ARM.cpp:1230` |
| ITCM data plus ITCM fetch not serialised | `ARM.h:283,295` |
| `EXMEMCNT` reset value guessed | `NDS.cpp:479-482` |
| `QDADD` Q on doubling marked CHECKME | `ALU.cpp:1120,1146` |

## 17. Hot path and speed

Per instruction: halted/IRQ test, T bit test, prefetch, condition, table call, one `AddCycles` call, timestamp add. Per data access: PU check, TCM compares, table lookup, region switch. Per slice (about 64 sysclocks, so roughly 8,500 times a frame): `NextTarget` scan, timers, GPU3D, `RunSystem`. Per scanline: LCD events and DMA checks.

| Speed-up | Keeps results because | Limit |
|---|---|---|
| Separate ARM9/ARM7, ARM/Thumb loops with cost and fetch functions inlined | same calls, static | the T bit can change on any jump |
| Fold `StopExecution` into one test per instruction | the union already allows it | order: halt before IRQ, `Cycles` carry |
| Cache the next event time, update on schedule/cancel, instead of scanning 25 slots | same minimum | overdue events and ties |
| Specialise handlers per register or condition | pure | code size |
| Lazy flags | only if materialised before any CPSR read, exception, savestate or trace hook | every `MRS`, mode switch and frame end |
| Page table for RAM and VRAM-free regions in bus reads | same bytes | `WRAMCNT`, TCM and PU changes; VRAM needs the `SyncVRAM` call; BIOS protection depends on `R15` |
| Keep a host pointer for instruction fetch | only if it goes stale exactly as `CodeMem` does | changes only on jumps |
| Precompute `AddCycles` results per page | pure function of small inputs | `R15 & 2`, `DataRegion` history |
| Do not build the icache arrays or `MemTimings` for DSi | unread | savestate layout is unaffected |
| Bulk DMA copy | only when both ends are plain RAM and no event or target falls inside | unit-by-unit timing table state, IRQ time, mid-line video reads |

What may not change: instruction order between CPUs (slice boundaries), the timestamp seen by any IO access, `NextInstr` contents, and everything written to savestates.

## 18. Port plan

### Size

| Source | Lines | Port effort |
|---|---|---|
| `ARM.cpp`/`.h` | 1,745 | about 700 matter; the rest is GDB, JIT |
| `ARMInterpreter*.cpp` | 2,824 | all, but mostly templated |
| `ARM_InstrTable.h` | 1,979 | generate |
| `CP15.cpp` | 1,048 | about 650 (icache dead) |
| `NDS.cpp`/`.h` | 4,799 | about 3,500; DSi and JIT branches drop |
| `DMA*` | 1,120 | all |

### Files and order

| Step | File(s) | Contents | Check with comparer columns |
|---|---|---|---|
| 1 | `bus_timing`, `memmap` | tables, RAM, `WRAMCNT` | unit tests against the tables above |
| 2 | `arm_core` | state, modes, pipeline, jumps, exceptions, savestate | `dumpstate` compare; `state` |
| 3 | `interp_alu`, `interp_branch`, `interp_psr` | templates, generated decode table | `insns`, `cpu` |
| 4 | `interp_ldst` | including `LDM/STM` edges | `insns`, `mainram`, `wram7` |
| 5 | `cp15` | PU, TCM | `itcm`, `dtcm`, `cpu`, `arm9_ts` |
| 6 | `cycles` | both `AddCycles` sets | `arm9_ts`, `arm7_ts`, `sys_ts` |
| 7 | `sched`, `run`, `irq`, `timers` | main loop | `events` (`scheduler`, `irq_set`, `irq_taken`), `sys_ts` |
| 8 | `io`, `ipc`, `math` | register switches | `io`, `events` (`io_write`), `unsaved` |
| 9 | `dma` | | `events` (`dma_start`), `arm9_ts`, `mainram`, `vram` |

Columns are those of `tools/judge/PROTOCOL.md`. Use `trace` to find the first differing instruction, `--events` for the first differing event.

Generate the decode table from the same templates used to write handlers, then diff the generated index-to-handler list against `ARM_InstrTable.h` so that index 0x03A stays wrong on purpose.

### Test hooks

| Area | Smallest input | Existing coverage |
|---|---|---|
| ALU, flags, multiplies | each form with shift amounts 0, 1, 31, 32, 33 and `rm=15` | armwrestler ALU screens; rockwrestler conditions, CLZ, saturating and DSP ops |
| Loads, stores, `LDM/STM` | base in list, empty list, `^` with and without R15 | armwrestler LDR and LDM screens; rockwrestler R15 loads, LDM/STM (reference itself fails one subtest; match the failure) |
| `EORS ... LSR #1` | one instruction | none known; write one |
| Cycle counts | run a fixed loop from main RAM, WRAM, ITCM, VRAM; read a timer | none; compare `arm9_ts` per instruction with `trace` |
| CP15 | overlapping regions then a permission write | rockwrestler TCM (reference fails one) |
| IPC | read empty FIFO after draining | rockwrestler IPCSYNC, IPCFIFO, IPCFIFO IRQ |
| DIV, SQRT | the inputs in section 13; `INT_MIN / -1` after a nonzero remainder | rockwrestler DIV and SQRT screens |
| `WRAMCNT` | save in mode 1, load while in mode 3 | rockwrestler WRAM CNT covers mapping, not the load case |
| IRQ sampling | raise IF from the other CPU mid-slice | `events` columns |
| DMA | main RAM to VRAM, over 120 units, both widths | none; `dma_start` events and `arm9_ts` |
| Sleep | ARM7 sleep, wake by key or lid | none |

## 19. Open points

- The result of the shift and TCM-size cases that are undefined C++ (`ROR Rs` above 32, TCM size fields of 23 and up) depends on the compiler. The stated values are what x86 is expected to do, not measured.
- Aborted `LDR`/`SWP` writes an uninitialised local, and an aborted `POP {pc}` jumps to one. No fixed value can match every build.
- Whether any real input leaves an event overdue enough to move a halted CPU backwards is untested.
- The `CurCPU == 1` path of `GXFIFOStall` (who writes the FIFO then) I did not trace beyond DMA and event handlers.
- Peripheral event delays (cart, SPI, RTC, wifi, SPU) are listed for tie order only; their owners should confirm them.

## 20. Recheck

I drew 25 lines from this document at random and re-read the source for each. Two were wrong and are fixed: the ARM9 does not rebuild `CodeRegion`/`CodeCycles` on load, and `DMA::Run` does not call `StopCPU` (`Start` does). A further targeted pass over exception entry, branches, CP15 writes and the control registers found one omission, also fixed: ARM7 `POSTFLG` bit 0 is sticky.

A later review read the sections against the source again, compared the decode tables with a script, and ran the rules for flags, shifter carry, saturation, multiply timing, the cycle merge formulas, DIV and SQRT against functions cut from the source over random and edge inputs, with no mismatches. None of this ran the emulator.
