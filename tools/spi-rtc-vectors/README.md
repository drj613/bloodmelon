# spi-rtc-vectors

Test vectors for the SPI bus and its chips (`core/nds/spi_*.blood`, `firmware.blood`), the
microphone behind it (`mic.blood`) and the real-time clock (`core/nds/rtc_*.blood`) from the
melonDS reference core, and the checker that compares those units with them. The checker builds
them alone, with a stand-in console that notes what they call. Test tooling, not part of the core.

Two kinds of check:

- **Vectors.** Constructed cases from the generator: register accesses, event completions, clock
  ticks, the host's inputs (pen, battery, start time, microphone cycles) and direct boot. After
  each step the checker compares the unit's savestate fields, the pending SPI event, the time of
  the next clock event, interrupts, power offs and the pen bit of EXTKEYIN. It compares the
  firmware image byte for byte and the range of bytes the guest wrote.
- **Streams.** A run recorded by [refcore](../refcore/STREAM.md): every call into the bus and the
  clock is made into the units, and every call they make is compared with the reference's.

## Build

The reference is upstream melonDS commit `94f9bf534cdd1e8f89232607241aef6ca9f23882`. Its source
tree is only read. The build reuses [refcore](../refcore/README.md) with its hooks. Needs Linux,
GCC, CMake, make, zlib, git and Python 3; the Blood side needs Blood 0.0.23.

```sh
cmake -S tools/spi-rtc-vectors -B .work/spirtc -DMELONDS_SRC=$PWD/melonDS
cmake --build .work/spirtc -j2
```

## Use

```sh
.work/spirtc/spirtcvec --out .work/vectors.bin --counts .work/counts.tsv
python3 tools/spi-rtc-vectors/run.py --work .work/spicheck vectors .work/vectors.bin
tools/spi-rtc-vectors/gate.sh --melonds melonDS --work .work/gate state.mln stream.bin
```

| Command | What it does |
|---|---|
| `spirtcvec --out FILE --counts FILE [--seed N] [--sessions N]` | writes the vectors and how often each path is taken; fails if one is not taken |
| `spirtcvec --bench STATE STREAM` | counts the reference's instructions for the calls of a stream |
| `run.py --work DIR vectors FILE...` | builds the checker and compares; `--unit DIR` takes the units from another directory |
| `run.py --work DIR stream STATE STREAM` | compares against a recorded run |
| `run.py --work DIR bench STATE STREAM` | counts the units' instructions for the calls of a stream |
| `plant.py --work DIR VECTORS...` | puts eight errors into a copy of the units, one at a time, and checks that the vectors catch each |
| `gate.sh --melonds DIR --work DIR [STATE STREAM]...` | all of the above and `blood-check --strict` |

`STATE` is the savestate the stream starts at, gzipped or not. `STATE` and `STREAM` come from a ROM
you supply. Keep them out of the repository.

The checker prints the first differences of each case and exits with 1 if there is any.

## What the units guarantee

- The host gives the firmware before the first reset: `firmware_generate` or `firmware_load`, then
  optionally `firmware_apply` with its own user settings. The generated image equals the
  reference's `Firmware(0)` byte for byte.
- The units read no clock, random number, setting or file. The start time goes in through
  `rtc_set_date_time`, the pen through `spi_set_touch`, the battery through `spi_set_battery_ok`.
- What the guest writes to the flash, `firmware_take_dirty` returns as one byte range since the
  last call. The host saves it.
- The microphone is silent, as the reference's is with no input.
- A time the guest sets is in `sys.guest.rtc.date_time`.

The checker loads and reads the units by the core's walks of the `SPIG`, `SPPW`, `SPFW`, `SPTS`,
`MIC.` and `RTC.` sections (`check/state.blood`).

A savestate does not hold the pen position, the length of the firmware image or the image itself.
After a load in a new process the image is the one the host gave, the pen is where the host next
puts it and at (0, 0) until then, where the reference has an uninitialized position. The dirty
range is empty.

## Known limits

- The DS only: none of the DSi's clock commands, alarm dates or touch controller.
- Flash offsets wrap at the image's length. The reference reads and writes past its buffer when
  the guest moves the user settings outside the image with the header word at 0x20.
- A loaded state may hold an output byte position of the clock past 7. The units take its low
  three bits; the reference reads past its array.
- The dirty range is the bytes written. The reference passes its frontend the whole settings area.
