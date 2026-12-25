# Programs for the main loop

A recorded run of ordinary software seldom writes `VCOUNT`, sleeps, fills the geometry
FIFO, feeds the display FIFO or reaches the interrupt registers by 8 or 16 bits. These DS
programs do. Both CPUs run each one and report what they read, and the whole run goes
through `run`.

## Run

The programs use the runner of the [remap programs](../remap/README.md), which needs clang,
ld.lld, Python 3, a refcore built with `-DREFCORE_HOOKS=ON`, and a build of
[core/nds](../../../core/README.md).

    ../remap/remap.py --ref REFCORE --core NDS --suite .

The exit status is 0 when every column of every program agrees with the reference.

## Programs

| Case | What it does |
|---|---|
| `lcd_lines` | `VCOUNT` writes of every kind, and the flags and interrupts of both CPUs after them |
| `lcd_registers` | `DISPSTAT`, `VCOUNT` and `DISPCAPCNT` in every width |
| `lcd_fifo` | the display FIFO fed by DMA, for the display, for a capture and for the DMA alone; when a capture runs |
| `irq_regs` | `IME`, `IE` and `IF` in every width at every offset |
| `halt` | halt and wake by `HALTCNT` and CP15, with `IME` on and off |
| `memctl` | `POSTFLG`, `EXMEMCNT`, `WRAMCNT`, `WIFIWAITCNT`, `POWCNT1`, `POWCNT2`, `BIOSPROT` |
| `bios_write` | writes to each BIOS and to the addresses beside it; a record counts only the first as memory accesses |
| `sleep` | sleep mode with events pending, ended by the real time clock |
| `gxfifo` | a full geometry FIFO under CPU and DMA writes |
| `dma_unaligned` | DMA to and from I/O registers at unaligned addresses |
| `spi_rtc` | power management, the firmware flash, the touch screen controller and the clock chip through their registers, their interrupts and the clock's ticks |
| `wifi` | the Wi-Fi unit's registers and RAM in every width, by the CPU and by DMA, its power switches, microsecond counter and interrupt, and a probe request that the built-in access point answers |
| `power_off` | the ARM7 turns the power off while both CPUs count; the run ends with that frame |

`cases/mainloop.h` has the macros the programs share, on top of
[`../remap/common.h`](../remap/common.h).

## What catches an error

`plants.py` puts one error at a time into a copy of core/, rebuilds core/nds and runs every
program. It fails unless the unchanged source passes all of them and a program catches every
error.

    ./plants.py --ref REFCORE --work /tmp/plants

| Plant | Error | Programs that catch it |
|---|---|---|
| `vcount-at-once` | a `VCOUNT` write takes effect at once | `lcd_lines`, `lcd_registers`, `dma_unaligned` |
| `vcount-ignored` | a `VCOUNT` write is dropped | `lcd_lines`, `lcd_registers`, `dma_unaligned` |
| `vcount-tested-early` | the tests for lines 0, 192 and 262 see a pending `VCOUNT` write | `lcd_lines` |
| `line-0-waits` | line 0 does no work while a `VCOUNT` write is pending | `lcd_fifo` |
| `line-192-waits` | no VBlank starts while a `VCOUNT` write is pending | `lcd_lines` |
| `line-262-waits` | the VBlank flag stays set if a `VCOUNT` write is pending | `lcd_lines` |
| `vcount-511` | the line after 511 does not wrap | `lcd_lines` |
| `vblank-again` | a set flag raises its interrupt again | `lcd_lines`, `lcd_registers` |
| `vmatch-bit8` | the line match drops its ninth bit | `lcd_lines` |
| `line-262` | the VBlank flag clears at line 261 | `lcd_lines` |
| `stat-writable` | `DISPSTAT`'s flags can be written | `lcd_registers` |
| `capture-mask` | `DISPCAPCNT` keeps every bit written | `lcd_registers` |
| `capture-read` | `DISPCAPCNT` reads as 0 | `lcd_fifo`, `lcd_registers` |
| `capture-stays` | the capture bit stays set after VBlank | `lcd_fifo`, `lcd_registers` |
| `fifo-dead` | the display FIFO moves nothing | `lcd_fifo`, `lcd_registers`, `dma_unaligned` |
| `fifo-dispcnt-unseen` | a `DISPCNT` write does not reach the FIFO | `lcd_fifo` |
| `fifo-capture-unseen` | a capture from the FIFO does not feed it | `lcd_fifo`, `lcd_registers` |
| `capture-enable-stays` | each later VBlank clears the capture bit too | `lcd_fifo` |
| `fifo-any-source` | a capture that reads VRAM feeds the display FIFO | `lcd_fifo` |
| `fifo-without-source` | a capture that takes only source A feeds the display FIFO | `lcd_registers` |
| `gx-power-swapped` | `POWCNT1` gives each half of the 3D engine the other's power bit | `memctl` |
| `io-not-aligned` | registers see an unaligned address | `dma_unaligned`, `wifi` |
| `bios-not-memory` | a BIOS access is not recorded as memory | `bios_write` |
| `bios7-on-arm9` | the ARM9 takes the ARM7's BIOS addresses for a BIOS | `bios_write` |
| `bios9-on-arm7` | the ARM7 takes the ARM9's BIOS addresses for a BIOS | `bios_write` |
| `bios7-too-long` | the ARM7's BIOS reaches one address further | `bios_write` |
| `bios9-too-long` | the ARM9's BIOS reaches one address further | `bios_write` |
| `ime-high-half` | a write to the high half of `IME` takes effect | `irq_regs` |
| `ie-high-half` | no 16-bit access to the high half of `IE` | `irq_regs` |
| `arm7-if16` | the ARM7 takes a 16-bit `IF` write | `irq_regs` |
| `arm7-needs-ime` | the ARM7 wakes only with `IME` on | `halt`, `sleep` |
| `arm9-wakes-without-ime` | the ARM9 wakes with `IME` off | `halt` |
| `prescaler-256` | the 256 prescaler counts by 128 | `sleep` |
| `dma7-no-timers` | no timer run after an ARM7 DMA turn | `dma_unaligned`, `wifi` |
| `timer3-unread` | timer 3 reads as 0 | `irq_regs` |
| `postflg9-bits` | the ARM9's `POSTFLG` keeps every bit written | `memctl` |
| `exmem7-bits` | the ARM7 writes all 16 bits of `EXMEMCNT` | `memctl` |
| `exmem7-read-width` | the ARM7 reads `EXMEMCNT` by any width | `memctl` |
| `exmem7-write-width` | the ARM7 writes `EXMEMCNT` by any width | `memctl` |
| `wifiwait-read-width` | `WIFIWAITCNT` is read by any width | `memctl` |
| `wifiwait-write-width` | `WIFIWAITCNT` is written by any width | `memctl` |
| `wramcnt-2-bits` | `WRAMCNT` keeps only its low two bits | `memctl` |
| `powcnt2-bits` | `POWCNT2` keeps all 16 bits | `memctl` |
| `exmem-keeps-7` | an ARM9 `EXMEMCNT` write clears the ARM7's 7 bits | `memctl` |
| `biosprot-twice` | `BIOSPROT` can be written again | `memctl` |
| `wifiwait-unpowered` | `WIFIWAITCNT` is written with Wi-Fi off | `memctl` |
| `sleep-no-shift` | due events stay behind during sleep | `sleep` |
| `sleep-fires-late` | due events move to the next clock during sleep | `sleep` |
| `sleep-arm9-timers` | the ARM9's timers count while asleep | `sleep` |
| `no-wake` | an interrupt does not end sleep | `sleep` |
| `wake-starts-frame` | waking starts a new frame | `sleep` |
| `stall-no-advance` | a stalled ARM9 jumps to the target | `gxfifo` |
| `dma-ignores-stall` | DMA goes on while the FIFO is full | `gxfifo` |
| `spi-read8` | the ARM7 has no 8-bit read of `SPIDATA` | `spi_rtc` |
| `spi-read16` | the ARM7 has no 16-bit read of the SPI registers | `power_off`, `spi_rtc` |
| `spi-read32` | the ARM7 has no 32-bit read of the SPI registers | `spi_rtc` |
| `spi-write8` | the ARM7 has no 8-bit write of `SPIDATA` | `spi_rtc` |
| `spi-write16` | the ARM7 has no 16-bit write of the SPI registers | `power_off`, `spi_rtc` |
| `spi-write32` | the ARM7 has no 32-bit write of the SPI registers | `spi_rtc` |
| `rtc-read8` | the ARM7 has no 8-bit read of the clock register | `spi_rtc` |
| `rtc-read16` | the ARM7 has no 16-bit read of the clock register | `spi_rtc` |
| `rtc-read32` | the ARM7 has no 32-bit read of the clock register | `spi_rtc` |
| `rtc-write8` | the ARM7 has no 8-bit write of the clock register | `spi_rtc` |
| `rtc-write16` | the ARM7 has no 16-bit write of the clock register | `sleep`, `spi_rtc` |
| `rtc-write32` | the ARM7 has no 32-bit write of the clock register | `spi_rtc` |
| `spi-no-irq` | a transfer ends without its interrupt | `spi_rtc` |
| `rtc-no-irq` | the clock raises no interrupt | `sleep`, `spi_rtc` |
| `rcnt-ignored` | the clock does not look at `RCNT` | `spi_rtc` |
| `spi-periodic` | a transfer is timed from the last one's end | `power_off`, `spi_rtc` |
| `rtc-one-shot` | the clock is timed from the CPU, not from its last tick | `bios_write`, `dma_unaligned`, `gxfifo`, `halt`, `irq_regs`, `lcd_fifo`, `lcd_lines`, `lcd_registers`, `memctl`, `sleep`, `spi_rtc`, `wifi` |
| `no-firmware` | the recorder's console starts with no firmware | `spi_rtc`, `wifi` |
| `power-stays-on` | the power bit does not stop the console | `power_off` |
| `power-off-cuts-slice` | the slice ends at the write that stops the console | `power_off` |
| `power-off-frame-goes-on` | the frame goes on after the console stops | `power_off` |
| `wifi-no-reset` | the Wi-Fi unit is not reset | `wifi` |
| `wifi-power-ignored` | a `POWCNT2` write does not switch the unit | `wifi` |
| `wifi-power-bit` | the unit takes bit 0 of `POWCNT2` | `memctl`, `wifi` |
| `wifi-power-unrecorded` | the unit's power switch is not recorded | `memctl`, `wifi` |
| `wifi-not-ticked` | the unit's event does nothing | `wifi` |
| `wifi-one-shot` | the unit is timed from the CPU, not from its last tick | `wifi` |
| `wifi-not-cancelled` | the unit cannot cancel its event | `wifi` |
| `wifi-irq-23` | the unit raises the SPI bus's interrupt | `wifi` |
| `wifi-irq-arm9` | the unit raises its interrupt on the ARM9 | `wifi` |
| `wifi-read8` | an 8-bit read of the unit is a 16-bit one | `wifi` |
| `wifi-read-unaligned` | the unit is read at an unaligned address | `wifi` |
| `wifi-write-unaligned` | the unit is written at an unaligned address | `wifi` |
| `wifi-write8` | an 8-bit write of the unit is a 16-bit one | `wifi` |
| `wifi-write32` | a 32-bit write of the unit is a 16-bit one | `wifi` |
| `wifi-on-arm9` | the ARM9 reaches the unit | `wifi` |

## Limits

- A direct boot sets the ARM7's `POSTFLG` and `BIOSPROT` before a program starts, so no
  program sees either change. `hooks_tests.blood` covers the `POSTFLG` write that only BIOS
  code may make, and `conductor_tests.blood` the one write `BIOSPROT` takes.
- The reference and the core may run different BIOS images, so no program reads one.
  `conductor_tests.blood` checks that a write leaves both unchanged.
- Only the ARM9 writes the geometry FIFO, so no program stalls it from the ARM7's side.
  `conductor_tests.blood` makes that call directly.
- The real time clock is the only source that ends sleep here. Keys and the lid are not
  covered, and `conductor_tests.blood` checks that an interrupt `IE` leaves off does not.
- No program here exercises a timer cascade or a control write to a running timer. The
  `timer-cascade`, `timer-prescalers` and `timer-reloads` streams of `refcore cases` do.
- The 2D and 3D engines, which the core does not have, are answered by the stream.
