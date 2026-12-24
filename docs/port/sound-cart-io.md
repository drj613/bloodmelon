# Sound, cartridge, SPI, clock, Wi-Fi and boot

What melonDS 94f9bf5 does for a DS (not a DSi), for the people writing the port. References are
`file:line` under `src/`. *Inferred* marks a conclusion from reading that has not been run; "run"
marks one confirmed by executing the reference.
Byte offsets of every saved field are in [savestate-format.md](savestate-format.md); "saved" below
means "in that table".

Sections: [shared scheduler facts](#shared-scheduler-facts), [sound](#1-sound),
[microphone](#2-microphone), [cartridge](#3-ds-cartridge), [SPI devices](#4-spi-power-firmware-touch),
[clock](#5-real-time-clock), [Wi-Fi](#6-wi-fi), [reset and boot](#7-reset-and-direct-boot),
[slot 2](#8-empty-slot-2), [host dependencies](#9-everything-that-reads-the-host),
[size and order](#10-size-order-and-checks).

## Shared scheduler facts

Everything here is driven by scheduler events, and these rules decide what must be copied.

| Fact | Where |
|---|---|
| Events run in ascending id order: 1 sound, 2 Wi-Fi, 3 clock, 5-8 cartridge, 9 SPI (0 LCD runs first) | `NDS.h:55-85` |
| The CPU slice ends at the earliest event if it is within 64 + 8 cycles, else after 64 cycles. **Any event, even one that does nothing, can move a slice boundary**, and so the ARM9/ARM7 interleaving. No event may be skipped, merged or delayed | `NDS.cpp:52-53`, `816-839` |
| `RunSystem` copies the scheduled mask before the loop. An event cancelled by an earlier handler in the same pass **still runs** if due; one newly scheduled waits for the next pass | `NDS.cpp:841-864` |
| Scheduling an already scheduled event is ignored | `NDS.cpp:1131-1137` |
| A periodic event is timed from its own previous time; a one-shot from the current CPU's time (ARM9 time shifted down to system cycles) | `NDS.cpp:1141-1149` |
| Event handlers run with the ARM7 as "current CPU", so a one-shot scheduled inside a handler counts from the ARM7 timestamp, which may be past the event's time | `NDS.cpp:1014`, `1144-1149` |
| In sleep, only the clock event runs; other due events, sound included, are pushed forward by the elapsed time. The wake-up target is the earlier of the sound and clock events | `NDS.cpp:866-924` |

All delays are in system cycles (33.513982 MHz).

## 1. Sound

### State

| Part | Saved | Not saved |
|---|---|---|
| mixer | `Cnt` u16, `MasterVolume` u8, `Bias` u16, `OutputLastSamples` s16[2], `MixInterval` u32, `Mute` bool | `ApplyBias`, `Degrade10Bit` (settings); `InterpType` per channel (setting) |
| 16 channels | 105 bytes each, all of the channel | - |
| 2 capture units | 51 bytes each, all of the unit | - |
| host output | nothing | two blip resamplers, `BlipTimer` int, `OutputBuffer` s16[2 x 2048] at 48 kHz, read and write positions u32, rate and skew (double), mutex |

Saved total 1799 bytes. `Volume`, `VolumeShift` and `Pan` are derived from `Cnt` but saved and
loaded as stored (`SPU.h:104-122`).

Reset does **not** clear some saved members, so they carry over from before: each channel's
`PrevSample`, `CurSample`, `NoiseVal`, ADPCM value, index, loop copies, current byte and FIFO
contents, the capture FIFOs, `OutputLastSamples` and `MixInterval` (`SPU.cpp:237-253`, `356-373`,
`734-748`).

### Interface

- One event, id 1, periodic. `SPU::Mix(cycles)` with `cycles = MixInterval / 2`
  (`SPU.cpp:853`, `1016`). `MixInterval` is 1024, so one sample per 512 sound-clock cycles, 32768 Hz
  (704 for 47 kHz, used by the DSi only; `SPU.cpp:297-309`). Reset schedules the first one 1024
  cycles ahead with parameter 0, so the first mix advances nothing (`SPU.cpp:253`).
- Reads sample data with `ARM7Read32`, writes capture data with `ARM7Write32`. No cycle cost, no
  interrupt.
- Calls `Mic.Advance(2 * cycles)` every mix (`SPU.cpp:987`).
- ARM7 registers 0x04000400-0x0400051F. POWCNT2 bit 0 clear sets `Mute` (`SPU.cpp:291-294`).

### Registers (`SPU.cpp:1181-1405`)

| Access | What works |
|---|---|
| read 8 | channel `Cnt` bytes; 0x500 (`& 0x7F`), 0x501; 0x508, 0x509 |
| read 16 | channel `Cnt` halves; 0x500, 0x504, 0x508 |
| read 32 | channel `Cnt`; 0x500, 0x504, 0x508, 0x510, 0x518 |
| write 8 | channel `Cnt` bytes; 0x500, 0x501, 0x508, 0x509 only |
| write 16 | `Cnt` halves; +8 timer reload; +0xA loop point; +0xC/+0xE length halves; 0x500, 0x504, 0x508, 0x514, 0x51C. **No 16-bit source address or capture destination** |
| write 32 | +0 `Cnt`, +4 source, +8 timer and loop point, +0xC length; 0x500, 0x504, 0x508, 0x510-0x51C |

Everything else reads 0. A 16- or 32-bit write to the timer (+8) of channel 1 or 3 also sets the
timer of capture unit 0 or 1; an 8-bit write reaches neither. A 32-bit write of a capture length
uses `val & 0xFFFF`.

Setters (`SPU.h:104-127`, `195-207`): channel `Cnt &= 0xFF7F837F`; volume and pan of 127 become
128; volume shift is `{4,3,2,0}[bits 8-9]`; key-on is latched only on bit 31 going 0→1 (the latch
survives until the channel next runs; the hold bit 15 is stored and does nothing). Source and
destination `& 0x07FFFFFC`. Loop point `(v & 0xFFFF) * 4`, length `(v & 0x1FFFFF) * 4` bytes.
Capture `Cnt &= 0x8F`, bit 0 cleared when bit 7 is 0; capture length `v * 4`, 0 becomes 4.
Master volume 127 becomes 128; `SOUNDCNT &= 0xBF7F`; `Bias &= 0x3FF`.

### Exact behaviour

**Order inside one mix** (`SPU.cpp:853-1017`):

1. Only if `SOUNDCNT` bit 15 is set (otherwise channels and captures are frozen):
   channels 0, 1, 2, 3 run; 0 and 2 are panned in; 1 and 3 are panned in unless bit 12 or 13
   removes them; channels 4-15 run and pan in order.
2. Capture 0, then capture 1, each if its bit 7 is set, fed `clamp(left >> 8)` or
   `clamp(right >> 8)` in s16. So capture writes memory after every channel has fetched.
3. Output select by `SOUNDCNT` bits 8-9 (left) and 10-11 (right): mixer, channel 1, channel 3 or
   both, using `(s64)ch * pan >> 10` (left uses `128 - Pan`); with both, each term is shifted and
   then they are added.
4. `x = (s64)x * MasterVolume >> 7`, then `x >>= 8`, then add `(Bias << 6) - 0x8000` (skipped only if
   the `ApplyBias` setting is off; it is on by default).
5. Muted (POWCNT2): output 0, but channels and captures still ran. Otherwise clamp to s16; in
   10-bit mode `& 0xFFC0`. With `SOUNDCNT` bit 15 clear the mixer input is 0 and the bias is still
   added.

**Channel step** (`SPU.cpp:632-721`): nothing if disabled, or (PCM or ADPCM) and
`Length + LoopPos < 16`; this test comes before key-on, so a too-short channel stays pending. Then a
latched key-on runs `Start`, so a channel starts at the next mix, not at the register write.
`Timer += cycles` (u32); while `Timer >> 16`, `Timer = TimerReload + (Timer - 0x10000)` and fetch
one sample. Several fetches per mix are possible. Then interpolate, `val <<= VolumeShift`,
`val *= Volume` (s32, cannot overflow), and pan with `(s64)` and arithmetic `>> 10`.

Format is `Cnt` bits 29-30. Format 3 is noise on channels 14-15, square wave on 8-13; on 0-7 the
channel is not run at all, so its key-on stays pending and bit 31 stays set (run)
(`SPU.h:139-160`).

**Start** (`SPU.cpp:462-488`): `Timer = TimerReload`; `Pos = -3` (-1 for square and noise);
`NoiseVal = 0x7FFF`; history and FIFO cleared; PCM and ADPCM fetch two 16-byte bursts at once.

**Sample FIFO** (`SPU.cpp:407-460`): 8 words. A refill happens when the level (u32) is 16 bytes
or less. A refill reads up to 16 bytes from `SrcAddr + FIFOReadOffset` with `ARM7Read32`, so a
source inside I/O has its read side effects; if the burst **starts** below 0x4000 it reads zeros
(the test is once per burst). At the end, repeat bit 0 rewinds to `LoopPos`; repeat mode 2 stops
fetching.

Mode 0 (manual, run): past the end the burst length is 0 and the level wraps below zero, so no
more data is fetched and the channel stays enabled. PCM repeats the 32 bytes left in the FIFO.
ADPCM holds its last value while `Pos` keeps counting (`556-572`). If the length is cut below the
read offset while playing, the burst length wraps to almost 2^32: the next refill performs about
2^30 reads across the whole address space (11 to 21 s on the test host; I/O side effects *inferred*),
then continues with the read offset equal to the new length and a wrapped level. The port can
reproduce the end state without the reads only if it is content to lose those side effects.

**Decoders** (`SPU.cpp:490-630`):

- PCM8 gives `byte << 8`, PCM16 the halfword. First sample on the third timer overflow
  (`Pos` reaches 0). At the end: loop sets `Pos` to the loop point; one-shot writes 0 and clears
  `Cnt` bit 31.
- ADPCM: header consumed at `Pos == 0` (value s16, index clamped to 88). No output until
  `Pos == 8`. Low nibble first. The difference is computed in u16; the value is clamped to
  **±0x7FFF**, not -0x8000. Index clamped 0..88. Loop state is captured when
  `Pos == LoopPos * 2` (after that nibble is decoded); looping restores it, reads a byte and
  outputs the restored value without decoding. With `LoopPos == 0` each pass consumes 3 bytes
  fewer than the loop length, so the data position drifts (run).
- Square: `PSGTable[duty][++Pos & 7]`.
- Noise: `if (n & 1) { n = (n >> 1) ^ 0x6000; out = -0x7FFF } else { n >>= 1; out = 0x7FFF }`.

**Interpolation** is a setting, off by default, and applies to PCM and ADPCM only. It is not
hardware behaviour. `samplepos = (u32)((Timer - TimerReload) * 0x100) / (0x10000 - TimerReload)`,
clamped to 0xFF. With `c` the current sample and `p0..p2` the previous ones, newest first:

| Mode | Result |
|---|---|
| linear | `(c*s + p0*(0xFF-s)) >> 8` |
| cosine | `(c*Cos[s] + p0*Cos[0xFF-s]) >> 14` |
| cubic | `(p2*K[s][0] + p1*K[s][1] + p0*K[s][2] + c*K[s][3]) >> 14` |
| SNES Gaussian | `G[0xFF-s]*C(p2) + G[0x1FF-s]*C(p1) + G[0x100+s]*C(p0) + G[s]*C(c)` with `C(x) = clamp(x >> 1, -0x3FFA, 0x3FF8)`; each product `>> 10`; sum clamped to s16 |

Tables are at `SPU.cpp:101-182`; the cosine one is built at compile time from a Taylor series, so
copy its values rather than recompute them in floating point.

**The interpolation setting changes emulated memory**, because capture reads the mixed result, and
it changes saved state: the sample history is updated only when it is on (`SPU.cpp:655`). An
exact comparison must use the same setting, and the port should treat "off" as the reference.

**Capture** (`SPU.cpp:734-850`): its own timer, same reload rule. 8-bit mode stores
`sample >> 8`, otherwise 16-bit; `Pos` advances 1 or 2 per step up to `Length`. Four words are
written when 16 bytes are buffered, stopping early at the end of the buffer (the flush always writes
up to four words whatever the level says, so changing the length mid-capture can write stale words). At the end a
remainder of 4 bytes or more is flushed; one-shot clears bit 7 and returns.

**Undefined behaviour to replace** (run): if the format bit changes from 8-bit to 16-bit while the
FIFO write position is odd, a 16-bit store can land at byte 15 and spill into the next member,
the FIFO read position (`788-796`); the following flush then reads outside the FIFO. The port must
pick a behaviour and the comparison must avoid the case. `Cnt` bits 0 and 1
(add to channel, capture from channel) are stored and **do nothing** (`SPU.cpp:865`, `881`).

**Width and rounding.** Channel values and mix sums are s32; pan and master volume multiply in
s64; all shifts of negative values are arithmetic; the final clamp is the only saturation besides
capture input and Gaussian input.

**Output rate and buffering** (`SPU.cpp:1019-1178`). The mix is s16 pairs at 16756991 / 512 Hz.
Changes are fed as deltas to a blip resampler; it is drained every 65536 sound cycles and at the
end of each frame. Its ratio is a fixed-point factor computed in `double`
(`blip-buf/blip_buf.c`), from `16756991.f * skew` and the output rate. Drained samples go to a
ring of 2048 frames at 48 kHz. **When nobody reads, the oldest frames are dropped**; nothing blocks
and emulation is unaffected. `ReadOutput` returns 0 when empty. The Qt frontend changes `skew` to
steer buffer level, so its resampled audio is not reproducible.

**Bit depth.** The constructor always leaves 16-bit output (`SPU.cpp:216`). The frontend selects
10-bit on a DS only when it re-applies settings to an existing console. Output only.

### Known differences from hardware (copy them)

Capture add and channel-source modes missing (`SPU.cpp:39-41`, `865`, `881`); other capture
sources and their bugs missing (`881`); square wave and noise on channels 0-7 silent; bias is
applied then centred on 0x200.

### Hot path

Per sample (32768 Hz): 16 channel steps and a mix; capture writes go through the ARM7 bus.
Safe: skip disabled channels from a bit mask; pick the decoder once per `Cnt` write; keep the
interpolation branch out of the default path; read sample data through a direct pointer when the
source range is plain RAM and the mapping is unchanged; do resampling lazily or off the
emulation thread. Limits: fetches must happen at the same mix as now (the CPU may overwrite the
buffer between them), capture writes must be visible from that point, and the event itself must
stay (scheduler rule above). Mixing several samples ahead is **not** safe.

### Size, order, tests

`SPU.cpp` 1405 and `SPU.h` 297 lines; about a third is interpolation and output handling.
Files: `spu_channel`, `spu_capture`, `spu_mix`, `spu_regs`, `spu_output` (needed only to match
resampled audio). Order: registers (column `io`), PCM channels (`audioraw`), ADPCM and noise
(`audioraw`), capture (`mainram`, `audioraw`), then resampling (`audio`).

Smallest inputs: a program that starts one channel of each format with a period near the mix
period and compares `audioraw`; a loop-end case for each repeat mode; a capture into a buffer
that another channel is playing. rockwrestler and armwrestler are CPU test programs and are not
aimed at sound.

## 2. Microphone

State (saved, 20 bytes): `OpenMask` u8, `CycleCount` u32, `CurSample` s16, `StopMask` u8,
`StopCount` u32[3]. Not saved: `InputBuffer` s16[2048] with positions and level.

The touch controller's channel 6 starts it and reads `CurSample`. `Advance` receives **system**
cycles (the mixer passes twice its sound cycles, `SPU.cpp:987`), consumes one input sample per
704 of them, refills from the host below a quarter full, and closes the source once it has gone
1120380 system cycles (two frames) without being started again (`Mic.cpp:176-216`). With no open
source it only zeroes `CycleCount`. A closed source reads 0; `CurSample` itself keeps its old
value across a close and reopen. With no host input it stays 0. Loading a state with a source
open clears the input buffer and calls `Mic_Start`. Pin: no microphone.

Port: 225 + 72 lines, but only `Start`, `Stop` and `Advance` with a silent input matter. Check
through `state` and the value read over SPI.

## 3. DS cartridge

### State

| Part | Saved | Derived, cached or unsaved |
|---|---|---|
| slot | `LogicalNum`, `CPUSelect`, `PowerState`, `CartActive`, `Key2_X`, `Key2_Y` (20 bytes) | `TransferIRQ`, `CardIRQ` (from `LogicalNum`); `Key1_KeyBuf` u32[0x412] (4168 bytes; built by command 0x3C, also left over from the secure-area work at insertion or direct boot; not rebuilt by a state load); event ids |
| interface, one per CPU | `SPICnt` u16, `SPIData` u8, `ROMCnt` u32, `ROMCommand` u8[8], seeds u64 x2, transfer position and length u32, `ROMData` u32[2], two FIFO positions and count u32, `ROMDataLate`, `SPISelected` (61 bytes) | - |
| any cartridge | `ResetState`, `CmdEncMode`, `DataEncMode`, `DSiMode`, `ROMCmd[8]`, `ROMAddr`, `SPISelected` | ROM image, `ROMMask`, `ChipID`, header, ROM-list parameters |
| retail | `SRAMLength`, `SRAM[L]`, `SRAMPos`, `SRAMCmd`, `SRAMAddr`, `SRAMStatus`, `SRAMSaveAddr`, `SRAMSaveLen` | `SRAMType` (from the ROM list) |
| infrared | `IRCmd` | `IRPos`, `IRVersion` |

Saved: 150 bytes for the slot section, `45 + L` for a retail cartridge.

### Interface

- Events 5/7 (ROM transfer, ARM9/ARM7 interface) with handlers receive, send, end; events 6/8
  (SPI byte done).
- ARM9 and ARM7 each have registers at 0x040001A0-0x040001AF and 0x040001B0-BB (seeds) and the
  data port 0x04100010 (32-bit). `AUXSPICNT` has 8- and 16-bit writes only: there is no 32-bit
  case at 0x040001A0.
- Raises transfer-complete and card interrupts, and starts cartridge-mode DMA when data is ready.

### ROM transfers (`NDSCart.cpp:745-1053`)

- `ROMCTRL` write: `val &= mask; new = (old & (~mask | 0x20800000)) | (val & 0xFF7F7FFF)`. Bit 29
  once set stays; bit 23 (data ready) is read-only; bit 15 copies the seeds into `Key2_X/Y` (bit
  reversed, 39 bits) and is not stored. Bit 31 is stored even when no transfer starts, and
  software can clear it mid-transfer without cancelling the event.
- A transfer starts only when the written bit 31 goes 0→1 with `AUXSPICNT` bit 15 set and bit 13
  clear.
- Size: `n = (ROMCnt >> 24) & 7`; 7 gives 4 bytes, 0 gives 0, else `0x100 << n`.
- The cartridge sees the command only if this CPU owns the slot and it is active.
- Cycle = 5 or 8 (bit 27). `gap = 8 + (ROMCnt & 0x1FFF)`, plus `(ROMCnt >> 16) & 0x3F` if there
  is data.
- Read: first word after `cycle * (gap + 4)`; then every `cycle * 4`, plus the second gap at each
  0x200-byte boundary. Size 0 ends after `cycle * gap`.
- Read FIFO is two words. When both are full the transfer stops; a read restarts it.
- A read clears data-ready. It is raised again at once only if all words have arrived and one is
  left; while the transfer is still running it stays clear until the next word arrives, even with
  a word in the FIFO.
- A read transfer ends **when the CPU takes the last word**, not on a timer: busy bit cleared,
  interrupt if `AUXSPICNT` bit 14.
- Reading the data port with no transfer running also runs the end handler, so it can raise the
  transfer interrupt and it flips the FIFO read position (`NDSCart.cpp:997-1027`). On a size-0
  transfer a read before the end event ends it early, and the event then ends it **again**, with a
  second interrupt (run). Both CPUs reach their own interface regardless of slot ownership
  (`NDS.cpp:3121`, `3832`).
- Write direction (bit 30): data ready at once; a word counts only when its top byte is written.
  The first word is sent after `cycle * gap`, each next one `cycle * 4` later (plus the second
  gap), and the end event follows the last by `cycle * 4`. With no data at a send time the
  transfer waits for the write. Reads of the data port then return the FIFO word and change
  nothing.
- Received data, by slot state (`863-893`): inserted, this CPU owns it: from the cartridge; not
  owner: 0xFFFFFFFF. No cartridge active: 0xFFFFFFFF if `PowerState == 1`, else 0.
- DMA start mode: 0x05 on the ARM9, 0x12 on the ARM7.

### Commands and encryption (`NDSCart/CartCommon.cpp:109-304`)

| `CmdEncMode` | Command | Effect |
|---|---|---|
| 0 | 0x00 | header read, address `& 0xFFF` |
| 0 | 0x90 | chip ID |
| 0 | 0x9F | 0xFFFFFFFF |
| 0 | 0x3C | switch to mode 1, build the KEY1 table from the game code and the ARM7 BIOS |
| 1 | decrypted high nibble 4 | `DataEncMode = 2` |
| 1 | 1 | chip ID |
| 1 | 2 | secure area read from `(cmd[2] & 0xF0) << 8` (command byte high nibble 2) |
| 1 | A | switch to mode 2 |
| 2 | 0xB7 | data read; the address is masked to the ROM size, then below 0x8000 becomes `0x8000 + (a & 0x1FF)` |
| 2 | 0xB8 | chip ID |

Command addresses are bytes 1-4 big-endian. Anything else returns 0, as does a cartridge held in
reset. Reads wrap inside a 4 KiB page and may be unaligned. KEY1 commands really are decrypted:
the 8 command bytes are one big-endian u64 (low word first), decrypted and written back
(`CartCommon.cpp:195-205`). **KEY2 is never applied**: `Key2_Encrypt` (`NDSCart.cpp:180`) has no
callers and data passes in the clear. Reset is held while the slot is inactive or the owning
CPU's `ROMCTRL` bit 29 is 0, and
either edge of it clears both modes, the stored command and the address
(`CartCommon.cpp:109-122`, `NDSCart.cpp:647-661`). Software cannot clear bit 29 once set, so after
start-up reset changes only with slot ownership or activity.

### KEY1 (`NDSCart.cpp:58-177`)

Table `K`, 0x412 u32 words. With `x`, `y` u32 and wrapping addition:

```
F(z)      = ((K[0x012 + (z>>24)] + K[0x112 + ((z>>16)&0xFF)]) ^ K[0x212 + ((z>>8)&0xFF)])
            + K[0x312 + (z&0xFF)]
encrypt(d): y = d[0]; x = d[1]
            for i = 0 .. 15:  z = K[i] ^ x; x = F(z) ^ y; y = z
            d[0] = x ^ K[16]; d[1] = y ^ K[17]
decrypt(d): the same with i = 17 down to 2; d[0] = x ^ K[1]; d[1] = y ^ K[0]
apply(code[3]):
            encrypt(code[1..2]); encrypt(code[0..1])
            for i = 0 .. 17:  K[i] ^= byteswap(code[i % 2])
            t = {0, 0}
            for i = 0, 2 .. 0x410:  encrypt(t); K[i] = t[1]; K[i+1] = t[0]
init(id, level):
            K = 0x1048 bytes at offset 0x30 of the ARM7 BIOS if it is a known original, else zero
            code = {id, id >> 1, id << 1}
            if level >= 1: apply; if level >= 2: apply
            if level >= 3: code[1] <<= 1; code[2] >>= 1; apply
```

The zero table is chosen by this code, not stored in the replacement BIOS. Command 0x3C does
`init(u32 at ROM offset 0xC, 2)` (0x3D, DSi cartridges only, uses a DSi table).

### Secure area

At insertion, if the ARM9 binary offset is in 0x4000-0x7FFF, its first word is 0xE7FFDEFF and the
word at +0x10 is not: write "encryObj" over the first 8 bytes, `init(gamecode, 3)`, encrypt all
0x800 bytes in 8-byte blocks, `init(gamecode, 2)`, encrypt the first 8 again (`525-552`). The ROM
image, and so the savestate's cartridge checksum, changes. Direct boot reverses it into a copy
(`334-363`): `init(2)`, decrypt the first 8; `init(3)`, decrypt all; if the result starts
"encryObj" set the first 8 bytes to two 0xE7FFDEFF, else fill all 0x800 with that word.

### Save memory

SPI: a byte written to `AUXSPIDATA` with `AUXSPICNT` bits 15 and 13 set and busy clear is handled
**immediately**; only the busy bit lasts, `8 * (8 << rate)` cycles; no interrupt. Chip select is
held while bit 6 is set. `AUXSPIDATA` reads 0 unless bits 15 and 13 are set and busy is clear.
`AUXSPICNT = (old & (~mask | 0x0080)) | (val & 0xE043)` with `val &= mask` first. While selected,
clearing bit 13 releases the chip and setting it again reselects (`NDSCart.cpp:1056-1134`).
**Quirk** (run): the release test is `old & ~val & bit 13` on the masked value, so an 8-bit write
of the **low** byte during a selected transfer also releases (flushing the save and clearing
write-enable) without marking the slot unselected, and the rest of that selection is lost.

The ROM list gives a save type 0-10, sizes {0, 512, 8K, 64K, 128K, 256K, 512K, 1M, 8M, 16M, 64M}
(`CartRetail.cpp:52-62`): 0 none (reads 0), 1 small EEPROM, 2-4 EEPROM or FRAM (2 address bytes, 3
above 64 KiB), 5-7 flash (3 address bytes), 8-10 NAND. A game not in the list gets type 2,
homebrew 0 (`NDSCart.cpp:440-443`). The first byte after select is the command and returns 0xFF,
except 0x06 and 0x04, which set and clear write-enable, return 0 and **do not advance the
position**, so the next byte is another command (`NDSCart/CartRetail.cpp:175-212`).

**A retail game with ordinary save memory needs:** the three retail kinds below, the ROM list
entry (save size and therefore kind), the chip ID, the secure area and the command modes. The
chip ID is `0xC2 | ((MiB - 1) << 8)` for 1-128 MiB, else `(0x100 - (size >> 28)) << 8`, plus
0x08000000 for NAND and 0x40000000 for DSi (`NDSCart.cpp:452-463`). Nothing else.

| Kind | Commands | Quirks |
|---|---|---|
| small EEPROM | 01, 05, 02/0A write, 03/0B read, 9F | status reads with 0xF0 set; no page wrap |
| EEPROM | 01, 05, 02, 03, 9F | writing status clears write-enable; no page wrap; address masked to size |
| flash | 05, 02, 03, 0A, 0B, D8, DB, 9F | **0x02 writes zeros**; 0x0B has one dummy byte returning 0; D8 and DB act when the third address byte arrives, filling 64 KiB or 256 bytes with **0** (not 0xFF) from that unaligned address; no status write |

`CartRetail.cpp:214-465`. Unknown commands read 0xFF, as does 9F. A status write stores
`(status & 1) | (val & 0x0C)` whether or not write-enable is set. Writes and erases need
write-enable.

**When the save is written to the host.** On chip-select release, if write-enable is set and at
least one byte was written: `WriteNDSSave(SRAM, len, addr & (len-1), count & (len-1))`, then
write-enable is cleared (`CartRetail.cpp:160-173`). A write of exactly the whole size therefore
reports length 0. Also on every successful savestate load (whole memory) and when the frontend
installs a save. The core writes no file itself; the Qt frontend queues the write and flushes about
two seconds after the last one, and again on exit.

A save file of the wrong size is accepted: the cartridge keeps the size from the ROM list, filled
with 0xFF, and copies as much of the file as fits (`CartRetail.cpp:56-74`). Without a file the
whole memory is 0xFF. A later `SetSaveMemory` overwrites only the first `min(file, size)` bytes
(`146-153`).

### Other cartridge types (not covered)

Needed only for particular titles or homebrew; port from the named file when wanted.

| Type | Chosen when (`NDSCart.cpp:465-502`) | What differs | File |
|---|---|---|---|
| NAND | chip ID has 0x08000000 (save types 8-10) | ROM commands 0x81, 0x82, 0x84, 0x85, 0x8B, 0x94, 0xB2, 0xB7, 0xD6; a 2 KiB write buffer and 128 KiB window in the savestate; overwrites the last 128 KiB of the save with 0xFF and ID data | `NDSCart/CartRetailNAND.cpp` |
| infrared | game code starts "I" | SPI bytes are prefixed: first reads 0, 0x00 passes the rest to the save, 0x08 returns 0xAA, **others return an uninitialised byte** | `CartRetailIR.cpp:77-107` |
| Bluetooth | game code starts "UZP" | every SPI byte returns 0 | `CartRetailBT.cpp` |
| homebrew | ROM looks like homebrew | DLDI patching, SD card image | `CartHomebrew.cpp`, `CartSD.cpp` |
| R4 | its header strings | flash cart with SD card | `CartR4.cpp` |
| DSi-only parts | DSi cartridge or console | 0x3D table, second ROM region | `CartCommon.cpp` |

### Known differences from hardware

DMA trigger is edge-like (`NDSCart.cpp:959-964`); write-direction FIFO bugs not emulated
(`811-822`); changing `CPUSelect` or speed mid-transfer unspecified (`597`, `1079`); flash writes
"done wrong" (`CartRetail.cpp:338`); no write protection.

### Hot path

Per 4 bytes: one event and one data-port read or DMA step. Safe: read ROM words through a pointer;
resolve the command once. Limits: one event per word at the same time, the two-word stall, and the
interrupt timing that follows from CPU draining. Do not turn a transfer into a block copy.

### Size, order, tests

Retail path: `NDSCart.cpp` 1137 + header 250, `CartCommon.cpp` 321, `CartRetail.cpp` 470,
infrared 107. ROM loading, DSi, homebrew and R4 can wait or go. Files: `cart_slot`, `cart_proto`,
`cart_save`, `key1`. Order: registers (`io`), mode 2 reads (`mainram`, timestamps), save memory
(`mainram`, `state`), modes 0-1 (only firmware boot and games that reset the card).
Smallest inputs: a timed `0xB7` read with each block size, comparing `arm9_ts`; write-enable,
page write, release, read back for each save kind.

## 4. SPI: power, firmware, touch

### State (saved, 51 bytes)

| Part | Saved | Unsaved |
|---|---|---|
| host | `SPICNT` u16 | - |
| power chip | `Hold`, `DataPos`, `Index`, `Data`, `Registers[8]`, `RegMasks[8]` | - |
| firmware flash | `Hold`, `CurCmd`, `DataPos`, `Data`, `StatusReg`, `Addr` | the image: 128 KiB generated, or the file. Reset does not clear `DataPos` in any of the three devices |
| touch | `DataPos`, `ControlByte`, `Data`, `ConvResult` | `TouchX`, `TouchY` (uninitialised until first set); `Hold` (unused) |

### Interface and behaviour (`SPI.cpp`)

- ARM7 0x040001C0 (`SPICNT`) and 0x040001C2 (data). Event 9. A 32-bit write is control then
  data (`NDS.cpp:4184-4186`).
- `SPICNT = (old & 0x0080) | (val & 0xCF03)`. Turning bit 15 off releases the selected device
  (`501-519`). Releasing clears `Hold` and `DataPos` (`SPI.h:56`). A 16-bit
  write to the data port sends the low byte; **8-bit writes to 0x040001C0/C1 do nothing and 8-bit
  reads give 0** (run).
- A data write is processed at once by device `(Cnt >> 8) & 3` (0 power, 1 flash, 2 touch); if
  bit 11 is clear the chip select is released; busy lasts `8 * (8 << (Cnt & 3))`; then interrupt
  if bit 14 (`521-565`). Reads give 0 while disabled or busy. 16-bit mode is not implemented.
- **Power chip** (`282-354`): first byte is the register index (low 3 bits), bit 7 = read. Writes
  are masked with `{7F,00,01,03,0F,00,00,00}`. Writing register 0 with bit 6 set in the value
  (before masking) powers off. Register 4 resets to 0x40. Register 1 is the battery flag, set by
  the host. The position never passes 1: every further byte of the same selection reads or writes
  the same register again.
- **Firmware flash** (`75-270`): 0x04/0x06 write disable/enable, 0x03 read (3 address bytes,
  address masked to the size), 0x05 status, 0x0A write (**ignores write enable**), 0x9F returns
  20 40 12 and then 0, others 0xFF. Releasing does not clear write-enable. Releasing after 0x02 or
  0x0A tells the host to save the settings region (`255-270`). 0x02 itself writes nothing.
- **Touch** (`386-448`): a byte with bit 7 starts a conversion; channel bits 4-6: 1 = Y, 5 = X,
  6 = microphone (`(sample ^ 0x8000) >> 4`), others 0xFFF; bit 3 keeps `& 0x0FF0`. The result is
  shifted out on the following bytes as `(r >> 5) & 0x7F` then `(r << 3) & 0xFF`. Coordinates are
  `x << 4`, `y << 4`; release is `y == 0xFFF` (`NDS::ReleaseScreen` passes `x = 0`), leaves both
  values unshifted and sets bit 22 of the key input.

The same byte that starts a new conversion returns data from the previous one, because the output
is computed before the command is looked at.

### Firmware content that affects emulation

| Content | Effect | Where |
|---|---|---|
| touch calibration | **patched at reset** to (0,0)→(0,0) and (255,191)→(255,191), both user-data copies, checksums recomputed | `SPI.cpp:75-92` |
| user settings (the valid copy with the higher update counter; copy 0 on a tie) | language, name, colour, birthday, etc.; 0x70 bytes copied into RAM at direct boot | `SPI_Firmware.cpp:353-397`, `SPI.cpp:129-157` |
| header: settings offset, data/graphics CRC, Wi-Fi code CRC | copied into RAM at direct boot | `SPI.cpp:148-153` |
| MAC address, channel mask, RF type and channel tables | Wi-Fi register reset values | `Wifi.cpp:106-240` |
| access point settings | what the game reads for Wi-Fi setup | - |
| size | address mask | `SPI.cpp` |

The generated firmware (`SPI_Firmware.cpp:95-256`): 128 KiB filled with 0xFF, console type DS
Lite, byte 0x2FF = 0x80, user settings at offset 0x1FE00 (`0x7FE00` masked by the size; the header
stores it `>> 3`), access points at 0x1FA00, user name "melonDS", English, birthday month 1,
MAC 00:09:BF:11:22:33, channels 0x3FFE, RF type 3, one preset access point. The frontend can
override name, language and so on from its configuration: pin them. Two linked consoles need
different MAC addresses (the Qt frontend adds the instance number to bytes 3, 4 and 5 in steps of
1, 0x44 and 0x10, `frontend/qt_sdl/EmuInstance.cpp:1740-1750`).

Checksums are CRC-16 with the reflected polynomial 0xA001 and a given start value
(`SPI.cpp:36-56`): 0 for the header and access points, 0xFFFF over 0x70 bytes for user data.
Reset recomputes all of them after patching the calibration.

Firmware is **not in the savestate**. It must be identical on both sides, byte for byte.

Port: `SPI.cpp` 566, `SPI.h` 171; `SPI_Firmware.cpp` 421 and `.h` 569, mostly structure layout.
The port can take the firmware image as a blob produced by the reference and skip generating it.
Files: `spi`, `power`, `flash`, `touch`. Hot path: none worth tuning. Check: `io`, `state`, and a
program that reads the whole flash, reads all power registers and samples a held touch point.

## 5. Real-time clock

### State

Saved, 68 bytes, everything: `IO` u16, serial input byte and counters, `Output[8]`, output bit and
byte position, `CurCmd`, the 32-byte state block (status 1 and 2, BCD date and time [7], two
alarms, adjust, free register, interrupt flags, 2 padding bytes, minute counter, DSi extras),
`TimerError` s32, `ClockCount` u32.

### Interface

Event 3 at 32768 Hz: `n = 33513982 + TimerError; delay = n >> 15; TimerError = n & 0x7FFF`
(`RTC.cpp:513-524`). It runs in sleep mode. Register 0x04000138, ARM7. Raises the ARM7 RTC
interrupt only when `RCNT & 0xC100 == 0x8100` and the flag goes from clear to set
(`216-230`).

### Behaviour

- Time advances from the emulated timer only: a second every 32768 ticks. The first tick is
  one-shot with error 0, later ones periodic. **The host clock is never read by the core.**
  `SetDateTime` is the only way in (`158-206`); the year is `year % 100` (negative becomes 0), each
  other out-of-range field becomes its minimum (month and day 1, time 0);
  `days = y*365 + (y+3)/4 + days of the earlier months + (day - 1)`, weekday `(6 + days) % 7` (2000-01-01 = 6); the PM bit 0x40 is set from hour
  12 and subtracted in 12-hour mode; it clears the "power lost" bit. It does not reset the tick
  phase.
- Serial protocol (`883-944`): bit 2 is chip select (rising edge resets the shifter), bit 1
  clock, bit 4 direction, bit 0 data; a bit moves on each write with the clock bit low; LSB first;
  output stops advancing at byte 7. A command byte with high nibble 6 is bit-reversed
  (`843-874`). `IO` keeps bit 0 when the write is not an output write.
- Reading status 1 clears its top four bits after returning them. Writing status 1 with bit 0
  resets the whole state; changing the 12/24-hour bit converts the hour.
- Date writes are sanitised field by field (a value out of range or with a bad BCD digit becomes
  the field's minimum): year 00-99, month `& 0x1F` 01-12, day `& 0x3F` 01-31, weekday `& 7` 0-6,
  hour `& 0x3F` 00-23 or 00-11, minute and second `& 0x7F` 00-59. A day past the month's end then
  rolls the month. Writing date or time calls the host's `WriteDateTime` (`601-606`). Data bytes
  sent after a read command are still handled as command data.
- Counting is in BCD: year 0x99 wraps to 0x00; a minute carry sets interrupt flag bit 0.
- Year is a leap year if `year % 4 == 0`. An invalid month has 0 days.
- Each tick: `ClockCount += 1`; if `ClockCount & 0x7FFF == 0` count a second, else at 4 clear the
  minute-carry flag; then evaluate the periodic interrupts.
- The interrupt line: status 1 bits 4 and 5 are set with the flags and stay until status 1 is
  read.
- `RTC::Reset` does not reset the date, status, the serial output bit or `IO` (`51-64`); the
  constructor clears the state (month and day 1) and sets status 1 to 0x82. `IO` is not
  initialised there.

**Interrupt sources** (`237-374`). `INT1 = status2 & 0x0F`; events are a minute carry, a 32 kHz
tick, or a write of status 2. `c = ClockCount`.

| INT1 | Flag 0x10 |
|---|---|
| 0 | cleared by a status 2 write |
| 1, 5 | on a status 2 write, or a tick with `c & 0x3FF == 0`: `mask` = bits 0-4 of the third alarm-1 byte selecting 0x4000, 0x2000, 0x1000, 0x800, 0x400; set if `mask != 0 && (c & mask) != mask`, else clear |
| 2, 6 | set on a minute carry, or a status 2 write while the carry flag is set |
| 3 | set as mode 2; cleared on the tick with second 0x30 and `c & 0x7FFF == 0` |
| 7 | set as mode 2; cleared on the tick with second 0 and `c & 0x7FFF == 256` |
| 4 | on a minute carry: set if alarm 1 matches (bit 7 of each byte enables weekday `& 7`, hour `& 0x7F`, minute `& 0x7F`), else clear |
| 8-15 | set then clear on each tick |

INT2: with `status2` bit 6, flag 0x20 follows alarm 2 on a minute carry; without it a status 2
write clears it.

**Pinning it:** call `SetDateTime` with fixed values once after reset (the harness default is
2000-01-01 00:00:00). Do not load a clock file and do not let the frontend set it from the host.
The Qt frontend sets host time plus a configured offset at boot and ROM load, not on savestate
load (`frontend/qt_sdl/EmuInstance.cpp:1203-1210`).

Port: 946 + 117 lines, one file. Hot path: the 32768 Hz tick; make the common case (no second
boundary, no interrupt work) a few instructions, but keep the event. Check: `state` after a run
that crosses a second, then `io` for each interrupt mode with `SetDateTime` just before a minute.

## 6. Wi-Fi

This section is the hardware model of one console plus the calls it makes to the host. The
transport behind those calls and ways of driving two consoles are in
[wifi.md](../research/wifi.md). Line numbers are in `Wifi.cpp` unless a file is named. Register
numbers are offsets from 0x04808000 (`Wifi.h:30-182`).

### State

Saved (38877 bytes, in this order, `243-316`): `RAM[0x2000]`, `IO[0x800]` u16, `Enabled`,
`PowerOn`, `Random` u16, `TimerError`, `BBRegs[256]`, `BBRegsRO[256]`, `RFVersion`, `RFRegs[64]`
u32, `CurChannel`, `USCounter`, `USCompare` u64, `BlockBeaconIRQ14`, `CmdCounter` u32,
`USTimestamp` u64, six TX slots (18 bytes each), `TXBuffer[0x2000]`, `RXBuffer[2048]`,
`RXBufferPtr`, `RXTime` s32, `RXHalfwordTimeMask`, `ComStatus`, `TXCurSlot`, `RXCounter`,
`MPReplyTimer` s32, `MPClientMask`, `MPClientFail` u16, `MPClientReplies[15 * 1024]`,
`MPLastSeqno` u16, `USUntilPowerOn` s32, `IsMP`, `IsMPClient`, `NextSync`, `RXTimestamp` u64.

| Slot | Name | Filled by |
|---|---|---|
| 0, 2, 3 | LOC1, LOC2, LOC3 | ports 0x0A0, 0x0A4, 0x0A8 |
| 1 | CMD (host's command frame) | port 0x090 |
| 4 | beacon | port 0x080 |
| 5 | multiplayer reply | ports 0x094 → 0x098 |

A slot holds `Valid`, `Addr` u16, `Length` u16, `Rate` u8 (1 or 2 Mbit/s), `CurPhase` u8,
`CurPhaseTime` s32, `HalfwordTimeMask` u32. `ComStatus` bit 0 = receiving, bit 1 = sending.

Unsaved: `RFChannelIndex[2]`, `RFChannelData[14][2]` (rebuilt from firmware at reset) and the
access point (`USCounter` u64, `SeqNo` u16, `BeaconDue`, two 2048-byte buffers, lengths,
`ClientStatus`). The transport's queues are outside the console and are not saved either, so
**loading a state does not restore a link**. A load calls `SetPowerCnt` (`NDS.cpp:764`), which
calls `MP_Begin` or `MP_End` only if the loaded `PowerOn` disagrees with the loaded registers.

Reset (`106-241`): RAM and registers 0; `Random` 1; `W_ID` 0x1440, or 0xC340 when the firmware
says DS Lite or iQue Lite; MAC and BSSID registers all ones; `W_PowerUS` 1; no current slot
(`TXCurSlot = -1`); `MPLastSeqno` 0xFFFF; baseband registers have fixed values (copy the list at
`120-145`; 0x69-0xFF read-only); channel tables come from the firmware's RF type.

### Power and the timer

The 8 µs event (id 2) exists only while `Enabled` (POWCNT2 bit 1) **and** `W_PowerUS` bit 0
clear (`331-373`). Turning on schedules it and calls `MP_Begin`; turning off cancels it and calls
`MP_End`.

```
c = 33513982 * 8 - TimerError          s32
delay = (c + 999999) / 1000000         system cycles, 268 or 269
TimerError = delay * 1000000 - c
```

The first event is one-shot from the current CPU's time with `TimerError = 0`, later ones are
periodic (`319-329`).

Transceiver power (`UpdatePowerStatus(p)`, `456-561`; p: 1 on, -1 off, 0 re-evaluate):

```
cur = (TRXPower == 1 ? 1:0) | (PowerState bit 9 clear ? 2:0)
req = cur
if PowerForce bit 15:            req = PowerForce bit 0 ? 0 : 3
else if ModeReset bit 0 == 0:    req = 0
else:
    if p == 0:  if (PowerState & 0x0202) == 0x0202:      p = 1
                else if (PowerState & 0x0201) == 0x0001: p = -1
    if p == -1 and PowerDownCtrl bit 0:  req = 0
    else if p == 1:   req = 3
    else if p == -1:  req = PowerDownCtrl != 0 ? 3 : 0
    else if PowerDownCtrl bit 1:  req = 3
if req == cur: return
req bit 0 and not cur bit 0:  TRXPower = 1; status 1
req bit 0 clear:  TRXPower = 2; if ComStatus == 0 { TRXPower = 0; status 9 }
req bit 1:  PowerState |= 0x100
            if not cur bit 1 and USUntilPowerOn == 0: USUntilPowerOn = -2048; IRQ 11
req bit 1 clear:  PowerState = (PowerState & ~0x101) | 0x200; USUntilPowerOn = 0
```

So waking takes 256 ticks; then `PowerState = 0`, status 1 and `UpdatePowerStatus(0)`
(`1776-1788`). "Status n" writes `W_RFStatus = n` and `W_RFPins` from
`{04,84,0,46,0,84,87,0,46,04}[n]` (`447-453`). While `PowerState` bit 9 is set nothing is polled
or sent.

### Interrupts

`SetIRQ(n)` sets `W_IF` bit n; the ARM7 Wi-Fi interrupt is raised when `IF & IE` goes from zero
to non-zero (`376-390`; also after writes to IE and IFSet).

| Bit | Meaning | Bit | Meaning |
|---|---|---|---|
| 0 | frame received | 9 | `RXBufCount` reached 0 |
| 1 | frame sent | 11 | transceiver waking |
| 2-5, 10 | never raised by the hardware model | 12 | command cycle finished |
| 6 | receive start | 13 | post-beacon (`BeaconCount2` expired) |
| 7 | transmit start | 14 | beacon time |
| 8 | `TXBufCount` reached 0 | 15 | pre-beacon |

- **13** (`392-403`): also powers down (`UpdatePowerStatus(-1)`) unless `ModeWEP & 7 == 3` or
  `PowerTX` bit 1.
- **14** (`405-433`), from the microsecond compare, the beacon counter or a forced write: unless
  forced, `BeaconCount1 = BeaconInterval` (even if nothing follows). Return if it comes from the
  beacon counter and `BlockBeaconIRQ14`, or if `USCompareCnt` bit 0 is clear. Else raise it,
  `BeaconCount2 = 0xFFFF`, `TXReqRead &= 0xFFF2`, start the beacon slot if port 0x080 bit 15,
  reload `ListenCount` from `ListenInterval` if 0, decrement it.
- **15** (`435-444`): also wakes if `PowerTX` bit 0.

### Registers

`Read` `2000-2101`, `Write` `2103-2465`; bus `NDS.cpp:2387-2720`.

- ARM7 only, 0x04800000-0x0480FFFF, and only with POWCNT2 bit 1; otherwise reads 0, writes
  ignored. An 8-bit read is a byte of the 16-bit read, **with its side effects**; 8-bit writes do
  nothing; a 32-bit access is two 16-bit ones. For 32-bit reads the source writes
  `Read(a) | (Read(a+2) << 16)`, whose evaluation order C++ leaves open: it matters only for the
  ports with read side effects (use low first, *inferred*).
- `WIFIWAITCNT` (0x04000206) is writable only with POWCNT2 bit 1; with `w` its value, ARM7 bus
  timings are `(16, {10,8,6,18}[w & 3], w&4 ? 4:6)` for 0x04800000 and
  `(16, {10,8,6,18}[(w>>3) & 3], w&0x20 ? 4:10)` for 0x04808000, and `(32,1,1)` with power off
  (`NDS.cpp:1336-1359`).
- Address `& 0x7FFE`: 0x4000-0x5FFF is RAM (`& 0x1FFE`), 0x2000-0x3FFF reads 0xFFFF, the rest is
  registers. The special cases match the **full** value, so in the mirrors at 0x1000, 0x6000 and
  0x7000 a read returns the stored array entry (no side effects, no masking) and a write stores
  the value unmasked, even into read-only ports.
- Read specials: 0x044 steps `r = (r & 1) ^ (((r & 0x3FF) << 1) | (r >> 10))`, not tied to time;
  0x0BC reads `& 3`; counters and compare read from their 64-bit variables; 0x118 reads
  `(CmdCounter + 9) / 10`; 0x15C returns `BBRegs[BBCnt & 0xFF]` when `BBCnt & 0xF000 == 0x6000`,
  else 0; BB and RF busy read 0; 0x0B6 reads `TXBusy & 0x1F`; 0x1D0-0x1DE clear on read.
- Receive data port 0x060 (below 0x1000 only): returns RAM at `RXBufReadAddr`, advances by 2 with
  wrap from `RXBufEnd` to `RXBufBegin`; if the new address equals `RXBufGapAddr`, adds
  `2 * RXBufGapSize` (wrapping again), and on a 0xC340 chip clears the gap size. Then a non-zero
  `RXBufCount` decrements, IRQ 9 at 0. Transmit data port 0x070 does the same on write (gap, no
  wrap at a buffer end, `& 0x1FFE`), IRQ 8.

| Write port | Effect |
|---|---|
| 0x004 ModeReset | stores bit 0; 0→1 sets port 0x27C = 5, 1→0 sets 0xA, both re-evaluate power; value bits 13 and 14 reset groups of registers (`2142-2177`) |
| 0x006 ModeWEP | `& 0x7F`; if `PowerTX` bit 1: mode 1 sets `PowerDownCtrl` bit 1, mode 2 sets 3, mode not 3 does `PowerState &= 0x300`; re-evaluate |
| 0x010 IF | write 1 to clear; 0x21C IFSet ORs `val & 0xFBFF` |
| 0x028, 0x02A | AIDLow `& 0xF`, AIDFull `& 0x7FF` |
| 0x030 RXCnt | bit 0 copies `RXBufWriteAddr` to the write cursor; bit 7 moves reply port 0x094 to 0x098 and clears 0x094; bit 15 calls `FireTX` **before the new value is stored**, so it tests the old bit 15; stores `& 0xFF0E` |
| 0x036 PowerUS | `& 3`, then switches the event on or off |
| 0x038 PowerTX | `& 3`; bit 1 applies the ModeWEP rule above and re-evaluates |
| 0x03C PowerState | only if `ModeWEP & 7 == 3`: `v = (old & 0x300) \| (val & 3)`; if `v & 0x300 == 0x200` clear bit 0, else clear bit 1; if bit 9 clear, clear bit 8; re-evaluate |
| 0x040, 0x048 | PowerForce `& 0x8001`; PowerDownCtrl `& 3` plus the ModeWEP rule; re-evaluate |
| 0x0E8, 0x0EA | USCountCnt `& 1`; USCompareCnt: bit 1 forces IRQ 14, **tested against the old bit 0**, then `& 1` |
| 0x0F0 USCompare0 | keeps `& 0xFC00`; value bit 0 sets `BlockBeaconIRQ14` |
| 0x118 CmdCount | `CmdCounter = val * 10` |
| 0x0AC, 0x0AE | clear bits of, or set bits of `TXReqRead`; the set also calls `FireTX` |
| 0x0B4 TXSlotReset | bits 0-3 clear bit 15 of LOC1, CMD, LOC2, LOC3; bits 6, 7 of 0x098, 0x094 |
| 0x080 TXSlotBeacon | **`IsMP` = bit 15** |
| 0x090, 0x0A0, 0x0A4, 0x0A8 | store, then `FireTX`. For CMD, bit 15 keeps its old value while `CmdCounter == 0` |
| 0x158, 0x17C | BB write when `BBCnt & 0xF000 == 0x5000` and the register is writable; RF serial transfer (`1938-1997`), which sets `CurChannel` to the channel whose two table values match, else 0 |
| 0x000, 0x034, 0x044, 0x054, 0x098, 0x0B0, 0x0B6, 0x0B8, 0x15C, 0x15E, 0x180, 0x19C, 0x1A8, 0x1AC, 0x1C4, 0x210, 0x214, 0x268 | ignored |

Everything else is stored as written.

### One tick

`USTimer` (`1753-1935`), in this order. All later steps see the changes of earlier ones.

1. `USTimestamp += 8`.
2. Associated client with `ComStatus == 0`: if `RXTimestamp != 0 && USTimestamp >= RXTimestamp`,
   set it to 0 and start receiving. Then, if `USTimestamp >= NextSync`, `CheckRX(2)`: this runs
   even if a receive was just started.
3. If `USTimestamp & 0x3F8 == 0`: access point millisecond tick.
4. If `USUntilPowerOn < 0`: add 8; on reaching 0, finish waking.
5. If `USCountCnt`: `USCounter += 8`; `up = USCounter & 0x3FF`. If `USCompareCnt`: IRQ 15 when
   `((BeaconCount1 << 10) | (0x3FF - up)) & ~7 == PreBeacon & ~7`. Then, if `up & ~7 == 0`, the
   millisecond timer (`1727-1751`), which runs even with `USCompareCnt` 0:
   - if `USCompareCnt` and `USCounter & ~0x3FF == USCompare`: clear `BlockBeaconIRQ14`, IRQ 14 (compare);
   - if `BeaconCount1 != 0`: decrement; at 0, IRQ 14 (beacon counter);
   - if `BeaconCount1 == 0`: reload from `BeaconInterval`;
   - if `BeaconCount2 != 0`: decrement; at 0, IRQ 13.
6. If `CmdCountCnt` bit 0: `CmdCounter` falls by 8, not below 0. `ContentFree` (0x10C) likewise.
7. If `ComStatus == 0`:
   - if `TXBusy != 0`: with `PowerState` bit 9, set `TXCurSlot = -1` and leave the bits; else
     `ComStatus = 2` and `TXCurSlot` = first of bit 7 → slot 5, 4 → 4, 3 → 3, 2 → 2, 1 → 1, 0 → 0;
   - else: if not an associated client or `USTimestamp > NextSync` (strictly), and
     `RXCounter & 0x1F8 == 0`, `CheckRX(0)`. Then `RXCounter += 8` (so one poll per 512 µs of
     idle).
8. If `ComStatus` bit 1: advance the current slot (`ProcessTX`). When it reports "finished": with
   `PowerState` bit 9, `TXBusy = 0`, `TRXPower = 0`, status 9; then choose the next slot by the
   same priority, or if `TXBusy` is 0 set `TXCurSlot = -1`, `ComStatus = 0`, `RXCounter = 0`.
9. If `ComStatus` bit 0: advance the receive (below).
10. Schedule the next tick.

A sender therefore cannot be interrupted by a receive, and a new transmit request waits for the
current receive to end. A slot picked in step 7 or 8 starts from whatever `CurPhase` and
`CurPhaseTime` it last had if nothing set it up (next heading).

### Transmit

**Requests** (`FireTX`, `751-794`). Nothing happens unless `RXCnt` bit 15 is set. Candidates are
slots with port bit 15 (LOC1 = bit 0, CMD = 1, LOC2 = 2, LOC3 = 3), and `TXReqRead`, and not
already in `TXBusy`. **All candidates are OR-ed into `TXBusy`, but only the highest-numbered one
is set up.** The others are later run with stale slot state: a finished LOC slot has
`CurPhase == 1` and `CurPhaseTime <= 0`, so on its first tick it is reported sent without sending
anything (run). A CMD slot replays its old phase 3 or 13 the same way, and a never-used slot runs
phase 0 on RAM address 0 with length 0 (*inferred*).

- LOC (`674-692`): `Addr = (port & 0xFFF) << 1`, `Length = u16 RAM[Addr+0xA] & 0x3FFF`,
  `Rate = RAM[Addr+8] == 0x14 ? 2 : 1`, phase 0, `CurPhaseTime = preamble`.
- Preamble (`564-569`): 192 µs at rate 1, or when `W_Preamble` bit 2 is clear; else 96.
- CMD (`694-730`): sets `MPClientFail = 0xFFFE`, then the slot as above; `MPClientMask = u16
  RAM[Addr+38] & MPClientFail` and `MPClientFail &= MPClientMask` (both become the client mask
  without bit 0). `duration = preamble + Length*(rate 2 ? 4:8) + 112 +
  (10 + CmdReplyTime)*clients + 32*(rate 2 ? 4:8)`. If `CmdCounter > duration + 100`: phase 0,
  time = preamble. Else phase 13 (fail), time = `CmdCounter - 100`. Then wakes the transceiver.
- Beacon (`732-749`): slot 4 as LOC, and `TXBusy |= 0x10`; no `RXCnt` or request test.

**Phases** (`939-1197`). Each call subtracts 8 from `CurPhaseTime`; while still positive, phase 1
increments `W_RXTXAddr` when `CurPhaseTime & HalfwordTimeMask == 0` and phase 2 runs the reply
window. At zero or below:

| Phase | Actions | Next, time |
|---|---|---|
| 0 preamble done | IRQ 7; status 8 for slot 5 else 3; `W_RXTXAddr = Addr >> 1`; **send the frame** (not slot 5, already sent). Slots 0, 2, 3: a deauthentication frame (control low byte 0xC0) from an associated client clears `IsMP`, `IsMPClient` | 1; `Length * (4 or 8)`; mask 0 at rate 2, 8 at rate 1 |
| 1 sent, slot 0, 2, 3 | `RAM[Addr] = 1` (u16), `RAM[Addr+5] = 0`; clear busy bit; `TXStat = 0x0001 / 0x1001 / 0x2001`; IRQ 1; clear bit 15 of that LOC port; status 1; `FireTX` | finished |
| 1, slot 4 | `RAM[Addr] = 1`, `RAM[Addr+5] = 0`; clear bit; if `TXStatCnt` bit 15: `TXStat = 0x0301`, IRQ 1; status 1; `FireTX` | finished |
| 1, slot 5 | `RAM[Addr+5] = 0`; if `TXStatCnt` bit 12: `TXStat = 0x0401`, IRQ 1; status 1; clear bit 7; `FireTX` | finished |
| 1, slot 1 | `RAM[Addr+5] = 0`; if `TXStatCnt` bit 14: `TXStat = 0x0800`, IRQ 1; status 5; `MPReplyTimer = 16 + preamble`; if `MPClientMask`: `res = MP_RecvReplies(...)`; `MPClientFail &= ~res` | 2; `112 + (10 + CmdReplyTime) * clients` |
| 2 reply window over | IRQ 7; status 8; `W_RXTXAddr = 0xFC0`; increment the byte counters 0x1D0+i of failed clients; **send the ack** | 3; `32 * (4 or 8)` |
| 3 ack sent | `RAM[Addr] = MPClientFail ? 5 : 1`, `RAM[Addr+2] = MPClientFail`; if none failed count the send; `TXSeqNo + 1`; if `TXStatCnt` bit 13: `TXStat = 0x0B01`, IRQ 1; clear busy bit 1 and port bit 15; status 1; IRQ 12; `FireTX`. The retry branch is compiled out (`1159`) | finished |
| 10 (slot 5, no valid reply) | IRQ 7; status 8 | 11; 112; mask all ones |
| 11 | `TXSeqNo + 1`; clear bit 7; status 1; `FireTX` | finished |
| 13 (command did not fit) | clear bit 1 and port bit 15; `RAM[Addr] = 5`; `TXSeqNo + 1`; status 1; IRQ 12; `FireTX` | finished |

In phase 2, on each tick before the end: `MPReplyTimer -= 8`; when `<= 0` and `MPClientMask != 0`,
take its lowest set bit `i`; if bit `i` is not in `MPClientFail`, start receiving reply `i`
(`MPClientReplyRX`); add `10 + CmdReplyTime` to the timer and clear the bit.

"Count the send" (`581-586`) reads the byte at `Addr+4`, adds 1 saturating at 255 and writes a
halfword, clearing `Addr+5`.

**Sending a frame** (`TXSendFrame`, `601-672`), with a 12-byte hardware header at `Addr`
(status, two unused halfwords, retry count, rate at +8, length at +0xA) and the 802.11 frame at
`Addr+12` (slot addresses are not bounds-checked, so one near the end of RAM runs past it: a port
must mask or bound, *inferred*):

1. `noseq = 2` if `RAM[Addr+4] != 0`; else 1 for slot 1 when port 0x090 bit 14.
2. If `noseq == 0`: unless `TXHeaderCnt` bit 2, write `TXSeqNo << 4` into the frame at offset 22
   (**in console RAM**); `TXSeqNo = (TXSeqNo + 1) & 0xFFF`.
3. If frame control bit 14 (encrypted) and `WEPCnt` bit 15: write the u32 0x22334466 at
   `(Addr+12+len-7) & ~1` in RAM (no real check value is computed).
4. `len = min(len, 0x1FF4 - Addr)`; copy `12 + len` bytes to `TXBuffer`. If `noseq == 2` set
   frame control bit 11 (retry) in the copy.
5. If `CurChannel == 0` stop: nothing is sent, but everything above and the timing still happen.
6. Set `TXBuffer[9] = CurChannel` and call by slot:

| Slot | Call | Also |
|---|---|---|
| 0, 2, 3 | `MP_SendPacket(TXBuffer, 12+len, USTimestamp)` | then `WifiAP::SendPacket` if not `IsMP` |
| 4 | `MP_SendPacket`, same | first writes `USCounter` (u64) at frame offset 24; never to the access point |
| 1 | `MP_SendCmd` | first writes `MPClientMask` at frame offset 26 |
| 5 | `MP_SendReply(..., aid = W_AIDLow)` | first counts the send |

### The command cycle

The host's frame body starts with the reply time (u16, µs) and the client mask (u16); its first
address is 03:09:BF:00:00:00. Replies are addressed to 03:09:BF:00:00:10 and the ack to
03:09:BF:00:00:03 (`42-44`).

```
host                                    client (associated, W_AIDLow = i)
CMD: preamble, then MP_SendCmd  ──────▶ CheckRX(2) takes it, sets RXTimestamp/NextSync
     transmit Length*(4|8)              clock reaches RXTimestamp: receive starts (IRQ 6)
     end: MP_RecvReplies (blocks) ◀───  receive ends (IRQ 0): SendMPReply -> MP_SendReply now
     reply window: copy reply i into    wait 16 + (time+10)*(lower-numbered clients) + preamble,
     the receive buffer when due        then "send" for Length*(4|8), IRQs and status only
     window over: MP_SendAck     ──────▶ receive the ack at its timestamp
     ack time; status in RAM, IRQ 12
```

**Client reply** (`829-888`, run from the end of receiving a CMD that names this client):

- If port 0x098 bit 15 (the previous reply): `RAM[slot 5 Addr] = 1` (u16).
- Rate 2. Port 0x098 = port 0x094, port 0x094 = 0.
- If 0x098 bit 15: `Addr`, `Length` from it; valid if `preamble + Length*4 <= reply time`.
- Valid: phase 0 and `TXSendFrame(slot, 5)` **at once**, stamped with the receive-end time.
  Invalid: phase 10 and a default reply.
- `CurPhaseTime = 16 + (reply time + 10) * n + preamble`, `n` = bits set in the client mask at
  positions 1 to `W_AIDLow - 1`. `TXBusy |= 0x80`. (In phase 0 the slot therefore waits for its
  turn, then plays out the transmit time without sending again.)

A CMD that does not name this client, or arrives with `W_AIDLow == 0`, gets
`MP_SendReply(nullptr, 0, USTimestamp, 0)` (`1486-1498`).

**Default reply** (`796-827`): 40 bytes; nothing if `CurChannel` 0. Header: length 28 at +0xA,
rate 0x14 at +8, channel at +9. Frame: control 0x0158, duration 0x00F0, BSSID, own MAC,
03:09:BF:00:00:10, `TXSeqNo << 4`, u32 0. **Header bytes 0-7 are uninitialised stack.**

**Ack** (`890-937`): 44 bytes; nothing if `CurChannel` 0. Header: length 32 at +0xA, rate 0x14 if
slot 1 rate is 2 else 0x0A, channel at +9, u32 at +0 as below; bytes 4-7 uninitialised. Frame:
control 0x0218, duration 0, 03:09:BF:00:00:03, BSSID, MAC, `TXSeqNo << 4`, `(CmdCounter+9)/10`,
`MPClientFail`, u32 0. The header u32 is the host's promise of how long it will stay silent:

```
if MPClientFail == 0:
    nextbeacon = (TXBusy & 0x10) ? 0 : (u32)(((BeaconCount1 - 1) << 10) + 0x400 - (USCounter & 0x3FF))
    r = (s32)min(CmdCounter, nextbeacon)          both u32
    if CmdCounter < 1000: r -= 210
    value = max(r - 32*(4|8), 0)
else:
    value = preamble of slot 1's rate
```

(`BeaconCount1 == 0` makes `nextbeacon` wrap to a huge number unless `USCounter & 0x3FF == 0`.)

**Receiving a reply on the host** (`1517-1556`): returns without effect if `PowerState` bit 9,
`RXCnt` bit 15 clear or `RXBufBegin == RXBufEnd`. Reads length (+10) and rate (+8) from
`MPClientReplies + (i-1)*1024`, applies the length crop below, copies `12 + length` bytes into
`RXBuffer`, stores rate at +6 and length at +8, and starts receiving. The only test is that bit
`i` was returned by `MP_RecvReplies`. For an encrypted reply the source moves bytes inside the
**old** `RXBuffer` before the copy overwrites them, so the 4 IV bytes are **not** removed here.

### Receive

**Taking a frame** (`CheckRX(type)`, `1558-1724`; type 0 = poll, 2 = wait for host). Returns at
once if `PowerState` bit 9, `RXCnt` bit 15 clear, or `RXBufBegin == RXBufEnd`: **a client that is
in one of these states does not wait for the host either**. Then loop:

1. Type 0: `MP_RecvPacket`; if it returns `<= 0` and not `IsMP`, `WifiAP::RecvPacket`. Type 2:
   `MP_RecvHostPacket`; a negative value clears `IsMP` and `IsMPClient`.
2. `<= 0`: return. Drop and take the next if shorter than 36, if u16 at +10 is not `rxlen - 12`,
   or if byte +9 is not `CurChannel` or `CurChannel` is 0.
3. Type 0 and not `IsMP`: drop if address 3 is the reply address, or address 1 is the command or
   reply address.
4. Encrypted (control bit 14): `len -= (RXLenCrop >> 7) & 0x1FE`, and if `len > 24` move `len`
   bytes from frame offset 28 to 24. Else `len -= (RXLenCrop << 1) & 0x1FE`. Not below 0. Store
   rate at +6, `len` at +8.

`good` means address 1 is a group address or our MAC. Then:

- Authentication, association request or response with a non-zero host timestamp and `good`:
  `BeaconCount2 += 10` if non-zero.
- Association response (control low byte 0x10), timestamp, `good`: if the AID (frame offset 28)
  is non-zero, `IsMP = IsMPClient = true`, **`USTimestamp = timestamp`**,
  `NextSync = RXTimestamp + len*(4|8)` (`RXTimestamp` still holds its old value). Receive now.
- Deauthentication, timestamp, `good`, associated client: leave the multiplayer state,
  `NextSync = 0`, receive now.
- Other `good` frame on an associated client: `RXTimestamp = max(timestamp, USTimestamp)`,
  `NextSync = RXTimestamp + len*(4|8)`; a command frame adds `112 + (reply time + 10) * clients`,
  an ack adds its header u32. **Reception starts later, at step 2 of a tick.**
- Anything else, including frames for other stations: receive now.

**Copying to RAM** (`StartRX` `1211-1237`, tick `1890-1932`). `RXTime = len * 4` at rate byte
0x14 else `len * 8`; mask 0 or 8; `RXTXAddr` = write cursor + 12 bytes (ring step: add 2,
`& 0x1FFE`, wrap from `RXBufEnd` to `RXBufBegin`); IRQ 6, status 6. Each tick `RXTime -= 8`, and
when `RXTime & mask == 0` one halfword of `RXBuffer` (from offset 12) goes to RAM at
`RXTXAddr`. `RXTime <= 0`: finish. Else if the advanced address equals `RXBufReadCursor`: the
buffer is full; `RXTime = 0`, status 1, and only if `TXCurSlot == -1` stop receiving (otherwise
the receive bit stays and copying continues).

**Finishing** (`1239-1515`). Clear the receive bit, `RXCounter = 0`, status 1 or, asleep, 9 with
`TRXPower = 0` (only if not sending). Then filter; returning means no header and no IRQ 0, though
the data is already in RAM:

1. Address 1 not a group address and not our MAC: drop. Encrypted and `WEPCnt` bit 15 clear: drop.
2. Flags start at 0x10. By frame type:

| Type | Rule | Flags added |
|---|---|---|
| management | BSSID match adds 0x8000. Beacon (subtype 8): needs match or `RXFilter` bit 0. Subtypes 0-5, 10-12: need match or `RXFilter` bits 9-10 | beacon: 1 |
| control | only PS-poll (control low byte 0xA0); needs match or `RXFilter` bit 11; adds 0x8000 on match | 5 |
| data | `ft = (control >> 8) & 3`; drop if `RXFilter2` bit `ft`; BSSID at frame offset `{16,4,10,none}[ft]`; match adds 0x8000, else needs `RXFilter` bit 11; retry bit needs `RXFilter` bit 0 | by address: see below |
| reserved (3) | accepted | - |

Data flags: address 3 = reply address: 0xF if control low byte is 0x50 else 0xE. Else address 1 =
command address: 0xC, and the frame is a **duplicate** if its sequence field equals
`MPLastSeqno`, which is then updated. Else address 1 = ack address: 0xD. Else 8. Then by subtype
`(control >> 4) & 0xF`: 0 and 4 pass; 1 needs `RXFilter` bit 7 if the flags' low nibble is 0xD,
bit 1 if it is not 0xE; 2 needs bit 2 unless the nibble is 0xC; 3 needs bit 3; 5 needs bit 8 if
the nibble is 0xF, else bit 4; 6 needs bit 5; 7 needs bit 6; above 7 is dropped.

3. Unless duplicate: write the 12-byte header at the write cursor, each halfword through the ring
   step: flags, 0x0040 at +2, rate at +6, length at +8, 0x4080 at +10. Then
   `RXBufWriteCursor` = `RXTXAddr` (advanced 2 if odd halfword) rounded down to 4 bytes; IRQ 0.
4. `flags & 0x800F == 0x800C` (our host's command, **duplicates too**): reply as above.
   `== 0x8001` (our BSSID's beacon): `USCounter = u64 at frame offset 24 + (len * (4|8) - 76)`,
   the bracket computed in u32.

### Calls to the host

`Platform.h:296-307`. Timestamps are the console's `USTimestamp`, in µs. The first 12 bytes of a
frame are the hardware header.

| Call | Made when | Return value |
|---|---|---|
| `MP_Begin`, `MP_End` | the Wi-Fi event starts, stops | none |
| `MP_SendPacket(data, len, ts)` | end of preamble, LOC and beacon slots | ignored |
| `MP_SendCmd(data, len, ts)` | end of preamble, CMD slot | ignored |
| `MP_SendReply(data, len, ts, aid)` | client, at the end of receiving the CMD; `len` 0 for "not named" | ignored |
| `MP_SendAck(data, len, ts)` | host, end of reply window | ignored |
| `MP_RecvPacket(data, &ts)` | idle poll every 512 µs | frame length with header; `<= 0` none |
| `MP_RecvHostPacket(data, &ts)` | associated client, every tick from `NextSync` until a frame arrives | `< 0` host gone; 0 nothing this time (asks again next tick); `> 0` frame |
| `MP_RecvReplies(data, ts, mask)` | host, end of CMD transmission, `ts` = now | bit `aid` set for each non-empty reply written at `data + (aid-1)*1024` |

The core checks no size on what the transport delivers beyond step 2 above. `RXBuffer` is 2048
bytes while the local transport accepts frames up to 2376 (`net/LocalMP.h:39`): a port must
bound it. A reply larger than 1024 bytes would overrun its neighbour's slot.

### Access point

`WifiAP.cpp`: always present, name "melonAP", channel 6, MAC 00:F0:77:77:77:77. Reset: counter
0x428888000, sequence 0x120. Each millisecond tick adds 0x400; a beacon is due when the low u32
of the counter has `& 0x1FC00 == 0` (every 131 ms). It accepts frames only on channel 6 and only
from a console that is not `IsMP`, answers probe, authentication, association and
de-authentication, and passes data to `Net_SendPacket` after association. Delivery order to the
console: due beacon, queued reply, then `Net_RecvPacket` frames for our MAC. With a network that
returns nothing it is deterministic.

### What depends on the host

Everything above is a function of console state and of **what each receive call returns and on
which tick**. With one console, a transport that returns nothing and a network that drops
everything, it is deterministic. The stock transport adds these dependencies:

- the 512 µs poll is non-blocking, so a frame is seen on this poll or a later one depending on
  thread timing;
- `MP_RecvHostPacket` and `MP_RecvReplies` block on the host clock (25 ms) and give up;
- association copies the host's timestamp into the client's clock;
- `MP_Begin`/`MP_End` of one console versus sends of the other; arrival order between several
  senders.

To be deterministic with two consoles: run both under one scheduler; give each a FIFO queue
filled by the other's `SendPacket`, `SendCmd` and `SendAck`; make a poll return only what was
sent on an earlier point of the shared clock (fix a tie rule); make both blocking calls **run the
other console** until the frame exists, or until it can no longer arrive (the other console is
itself waiting, or has gone a fixed distance ahead); never time out on the host clock. Replies go
to a second queue: discard those stamped earlier than `ts - 32`, and clear it on `SendCmd`, as
the stock transport does (`net/LocalMP.cpp`). The two consoles need different MAC addresses
([section 4](#4-spi-power-firmware-touch)). Comparing against the reference needs the same
driver on both sides.

### Worked exchange

Run on the reference with two consoles on one tick counter, host first on ties. Both: channel 7,
`W_PowerUS` 0, `ModeReset` 1, `RXCnt` 0x8001, `USCountCnt` and `CmdCountCnt` 1, `IE` 0xF000,
`Preamble` 0, receive ring 0x4C00-0x5F60, `RXFilter` 0xFFFF, host MAC = BSSID on both; client
`AIDLow` 1, ring write address 0x600 and read cursor 0x5FE. Host `IsMP` set, client not. Host:
an association response (control 0x0010, to the client, from and BSSID the host, AID 0xC001,
frame length 34) queued on LOC1 at tick 100; `CmdReplyTime` 500, `CmdCount` 2000 and a command
(control 0x0228, to the command address, from the host, length 36, reply time 500, mask 2) queued
at tick 400. Client: a 32-byte reply (control 0x0118, address 1 host, 2 client, 3 reply address)
in port 0x094. All frames at rate byte 0x14.

| Host tick | Host | Client tick | Client |
|---|---|---|---|
| 124 | `SendPacket` 46 bytes, ts 992 | 129 | poll returns it; `USTimestamp` = 992, `NextSync` = 136; receive starts |
| 141 | LOC1 sent (IF 0x2) | 145 | receive done; from 146 `RecvHostPacket` |
| 424 | `SendCmd` 48 bytes, ts 3392 | 146 | gets it (blocks until the host sends) |
| 442 | `RecvReplies` ts 3536 → 0x0002 | 429 | receive starts |
| 468 | reply reception starts | 446 | receive done; `SendReply` 44 bytes, ts 3528 |
| 520 | `SendAck` 44 bytes, ts 4160, value 15712 | 472, 488 | own reply slot: IRQ 7, then done |
| 536 | cycle done (IF 0x1002) | 525, 526, 541 | gets the ack; receives it; done |

Client ticks and client `USTimestamp` differ after association: the clock is the host's copy, not
the tick count.

### Known differences from hardware

Random generator and BB/RF busy flags are placeholders; RF status values 2, 4 and 7 are missing;
no retries; no real WEP; receive-buffer-full handling is approximate (`1910-1925`); an asleep or
receive-disabled associated client stops waiting for its host.

### Hot path, size, order, tests

With power on there is an event every ~268 cycles (125 kHz): make the idle tick a short test
chain (no receive, no send, no counters due). The event must stay. Games that never power Wi-Fi
cost nothing. `Wifi.cpp` 2476, `Wifi.h` 297, `WifiAP.cpp` 419 lines. Files: `wifi_regs`,
`wifi_timers`, `wifi_tx`, `wifi_rx`, `wifi_mp`, `wifi_ap`. Order: register file and reset values
(`io`, `state`), power and counters (`state`, interrupt timing), beacons and access point,
transmit and receive, multiplayer last. The comparer's `io` list has no Wi-Fi registers, so use
`state`, which holds RAM, registers, both buffers, the replies and the timestamps. Smallest
inputs: power on, set a microsecond compare and count interrupts over 100 frames; then the worked
exchange above with a logging transport.

## 7. Reset and direct boot

### Reset order (`NDS.cpp:444-560`)

Clock shift and RAM mask; CP15 reset; timestamps; bus timings; zero main RAM (4 MiB only),
shared and ARM7 WRAM; shared WRAM mapping 0; `EXMEMCNT` 0x6000 both; interrupt, post-boot, power,
IPC registers 0; `ARM7BIOSProt` 0 (`502`); `DivCnt`, `SqrtCnt` 0 (**operands and results keep
their old values**); Wi-Fi wait control set to 0xFFFF and then applied as 0; CPUs;
timers; DMA; scheduler; key input 0x007F03FF; then video, cartridge, slot 2, sound, microphone,
SPI, clock, Wi-Fi. Members without initialisers must be given a value by the port; the reference
harness zero-fills the heap.

### Direct boot (`NDS.cpp:293-437`)

Needed when the firmware is not bootable or the BIOS is not the original (`280-291`), which is the
default (FreeBIOS and generated firmware). In order: shared WRAM mapping 3; boot logo copied into
the ARM9 BIOS when FreeBIOS; cartridge header and IDs written to the top of main RAM; secure area
decrypted if the ARM9 binary starts in 0x4000-0x7FFF; binaries loaded; firmware values copied;
CP15 registers set; cartridge marked active in KEY2 mode; registers: ARM9 `R13` 0x03002F7C (IRQ
0x03003F80, SVC 0x03003FC0), ARM7 `R13` 0x0380FD80 (0x0380FF80, 0x0380FFC0), `R12` and `R14` =
entry; `EXMEMCNT` 0xE880 for **both** CPUs (the ARM9's write sets the shared bits; the ARM7's can
only change bits 0-6, `1251-1291`); post-boot flags 1; POWCNT1 0x820F; POWCNT2 0x0001; `RCNT`
0x8000; `AUXSPICNT` 0x8000 on both; sound bias 0x200; Wi-Fi wait control 0x30; `ARM7BIOSProt`
0x1204 (`360`). The cartridge is
also given `PowerState` 2 and `ROMCTRL` bit 29 on both interfaces (`NDSCart.cpp:565-577`), and
enters data mode (`CmdEncMode = DataEncMode = 2`).

### Defaults (`Args.h:89-109`)

FreeBIOS for both CPUs, generated firmware, interpolation off, 48000 Hz, bit depth automatic (see
sound). FreeBIOS is data (`FreeBIOS.cpp`, `FreeBIOS_Data.h`): the port embeds the same bytes. Its
code determines SWI results and timing, and because it is not an original BIOS the cartridge uses
an all-zero KEY1 table, which determines the re-encrypted secure area.

Port: part of the system file. Check: `dumpstate` at frame 0 against the reference, every column.

## 8. Empty slot 2

| Access (by the CPU that `EXMEMCNT` bit 7 selects) | Value |
|---|---|
| ROM space, 16-bit | `((addr >> 1) & 0xFFFF) \| decay`, decay `{FE08, 0, 0, FFFF}[(EXMEMCNT >> 2) & 3]` |
| save space | 0xFF |
| the other CPU, any | 0 |

`GBACart.cpp:993-1010`, `NDS.cpp:1361-1397`. Bus timings for the region still follow `EXMEMCNT`.
Nothing is saved but two zero words. No interrupt, no event.

## 9. Everything that reads the host

No `rand` and no wall clock in the DS core paths covered here.

| Input | Reaches emulation through | Pin |
|---|---|---|
| date and time | `SetDateTime`, called by the frontend | fixed value |
| keys, lid, touch | `SetKeyMask`, `TouchScreen`, `ReleaseScreen` each frame | recorded input |
| microphone | `Platform::Mic_ReadInput` | silent |
| battery level | power register 1 | full |
| firmware file, or generator settings | SPI flash, direct boot, Wi-Fi | fixed image |
| BIOS files | CPU, KEY1, cartridge checksum | FreeBIOS |
| save file | cartridge save memory | fixed input; drop writes |
| local wireless | `Platform::MP_*`, non-blocking polls and blocking waits with host-time timeouts | stub, or the driver in [section 6](#what-depends-on-the-host) |
| internet | `Platform::Net_*` | stub |
| audio settings | interpolation changes capture memory; bit depth and rate only the output | off, 16-bit |
| 3D threading | first frame after a load ([savestate-format.md](savestate-format.md)) | unthreaded |

Unpinnable by configuration, so the port must choose a value: members the reference never
initialises (divide and square-root registers, touch position, RTC `IO`, 3D command padding, the
infrared cartridge's reply byte, header bytes of the Wi-Fi reply and ack frames).

Host writes: cartridge save, firmware settings region, clock time.

## 10. Size, order and checks

| Area | Lines in the reference | Order | Columns |
|---|---|---|---|
| reset and direct boot | part of `NDS.cpp` | 1 | all, frame 0 |
| SPI and firmware | ~1700 (half structure layout) | 2 | `io`, `mainram`, `state` |
| clock | ~1060 | 2 | `io`, `state` |
| cartridge, retail | ~2300 | 2 | `io`, `mainram`, `arm9_ts`, `state` |
| sound | ~1700, plus `blip_buf` 344 | 3 | `audioraw`, `mainram`, `audio` |
| Wi-Fi | ~3200 | 4 | `state`, plus a log of the `MP_*` calls |
| savestate | `Savestate.cpp/h` 531 plus each `DoSavestate` | with each part | `state` |

The savestate is the best single check: it holds every saved field named here, so implement each
part's save routine with the part.
