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
| `lcd_fifo` | the display FIFO fed by DMA, for the display, for a capture and for the DMA alone |
| `irq_regs` | `IME`, `IE` and `IF` in every width at every offset |
| `halt` | halt and wake by `HALTCNT` and CP15, with `IME` on and off |
| `memctl` | `POSTFLG`, `EXMEMCNT`, `WRAMCNT`, `WIFIWAITCNT`, `POWCNT1`, `POWCNT2`, `BIOSPROT` |
| `bios_write` | writes to the BIOS, which a record holds as memory accesses |
| `sleep` | sleep mode with events pending, ended by the real time clock |
| `gxfifo` | a full geometry FIFO under CPU and DMA writes |
| `dma_unaligned` | DMA to and from I/O registers at unaligned addresses |

`cases/mainloop.h` has the macros the programs share, on top of `remap/cases/common.h`.

## What catches an error

`plants.py` puts one error at a time into a copy of core/nds, rebuilds it and runs every
program. It fails unless the unchanged source passes all of them and a program catches every
error.

    ./plants.py --ref REFCORE --work /tmp/plants

| Plant | Error | Programs that catch it |
|---|---|---|
| `vcount-at-once` | a `VCOUNT` write takes effect at once | `lcd_lines`, `lcd_registers`, `dma_unaligned` |
| `vcount-ignored` | a `VCOUNT` write is dropped | `lcd_lines`, `lcd_registers`, `dma_unaligned` |
| `vcount-511` | the line after 511 does not wrap | `lcd_lines` |
| `vblank-again` | a set flag raises its interrupt again | `lcd_lines`, `lcd_registers` |
| `vmatch-bit8` | the line match drops its ninth bit | `lcd_lines` |
| `line-262` | the VBlank flag clears at line 261 | `lcd_lines` |
| `stat-writable` | `DISPSTAT`'s flags can be written | `lcd_registers` |
| `capture-mask` | `DISPCAPCNT` keeps every bit written | `lcd_registers` |
| `capture-read` | `DISPCAPCNT` reads as 0 | `lcd_registers` |
| `capture-stays` | the capture bit stays set after VBlank | `lcd_registers` |
| `fifo-dead` | the display FIFO moves nothing | `lcd_fifo`, `lcd_registers`, `dma_unaligned` |
| `fifo-dispcnt-unseen` | a `DISPCNT` write does not reach the FIFO | `lcd_fifo` |
| `fifo-capture-unseen` | a capture from the FIFO does not feed it | `lcd_fifo`, `lcd_registers` |
| `io-not-aligned` | registers see an unaligned address | `dma_unaligned` |
| `bios-not-memory` | a BIOS access is not recorded as memory | `bios_write` |
| `ie-high-half` | no 16-bit access to the high half of `IE` | `irq_regs` |
| `arm7-if16` | the ARM7 takes a 16-bit `IF` write | `irq_regs` |
| `arm7-needs-ime` | the ARM7 wakes only with `IME` on | `halt`, `sleep` |
| `arm9-wakes-without-ime` | the ARM9 wakes with `IME` off | `halt` |
| `prescaler-256` | the 256 prescaler counts by 512 | `sleep` |
| `dma7-no-timers` | no timer run after an ARM7 DMA turn | `dma_unaligned` |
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

## Limits

- A direct boot sets the ARM7's `POSTFLG` before a program starts, so no program sees it
  change. `hooks_tests.blood` covers the write that only BIOS code may make.
- Only the ARM9 writes the geometry FIFO, so no program stalls it from the ARM7's side.
  `conductor_tests.blood` makes that call directly.
- The real time clock is the only source that ends sleep here. Keys and the lid are not
  covered.
- No program here exercises a timer cascade or a control write to a running timer.
- Devices the core does not have are answered by the stream.
