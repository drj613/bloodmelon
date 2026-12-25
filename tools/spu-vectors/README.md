# spu-vectors

Test vectors for the sound unit (`core/nds/spu.blood` and `spu_output.blood`) from the melonDS
reference core, and the checker that compares the Blood unit with them. Test tooling, not part of
the core.

A vector file holds every call into the reference's sound unit and every call the unit makes,
with arguments and timestamps, the unit's part of a savestate, and the audio each frame puts out.
The checker drives the Blood unit with the calls into it, answers its bus reads from the file,
and compares:

- every bus read and write, event schedule and microphone clock the unit asks for;
- every output sample and every register read;
- the unit's savestate fields after each frame and between constructed steps;
- the contents of the output buffer at the end of each video frame.

## Build

The reference is upstream melonDS commit `94f9bf534cdd1e8f89232607241aef6ca9f23882`. Its source
tree is only read. The build reuses [refcore](../refcore/README.md) with its hooks. Needs Linux,
GCC, CMake, make, zlib, git and Python 3; the Blood side needs Blood 0.0.23.

```sh
cmake -S tools/spu-vectors -B .work/spuvec -DMELONDS_SRC=$PWD/melonDS
cmake --build .work/spuvec -j2
```

## Use

```sh
.work/spuvec/spuvec cases .work/cases.vec
python3 tools/spu-vectors/run.py --work .work/spucheck .work/cases.vec
python3 tools/spu-vectors/plants.py --work .work/plants .work/cases.vec
```

| Command | What it does |
|---|---|
| `spuvec cases [--seed N] OUT` | records constructed register sequences and prints how often each path of the unit is reached; fails if one is not reached |
| `spuvec record --rom FILE [--save FILE] [--state FILE] [--input FILE] [--frames N] OUT` | records the sound unit's side of a run of a ROM you supply; the input script is [refcore's](../refcore/README.md#input-script) |
| `spuvec bench FILE...` | replays vector files into the reference's unit and counts instructions |
| `run.py --work DIR VECTORS...` | builds the checker and compares; `--silent` turns audio output off, `--bench` counts instead, `--unit DIR` takes `spu*.blood` from another directory |
| `plants.py --work DIR VECTORS...` | puts errors into a copy of the unit, one at a time, and checks that the vectors catch each |

The checker prints the first differences of each case and exits with 1 if there is any.

Recordings of a ROM contain its samples. Keep them out of the repository.

## What the unit guarantees

With audio output off (`sys.host.audio.on = false`), the unit mixes as with it on and skips the
resampler and the output buffer. Channels, capture, registers, memory accesses, event times,
samples and savestate fields are the same. `run.py --silent` checks this.

A savestate does not hold the resampler, its clock or the output buffer. After a load in a new
process they are as `Sys.new` leaves them: no pending samples, an empty buffer and a resampler at
zero level. The next change of the output level is measured from the saved last sample, so the
audio starts with an offset that the resampler's high-pass filter removes.

## Vector file

`SPUVEC01`, then chunks of a four-byte tag, a 32-bit length and the data.

| Tag | Data |
|---|---|
| `CASE` | name; a new console starts here |
| `STAT` | the sound unit's savestate section |
| `RECS` | 40-byte boundary stream records, see [refcore's STREAM.md](../refcore/STREAM.md) |
| `AUDI` | the frame's output, 16-bit stereo |
| `RSET` | the console's reset |
| `BIAS` | the 16-bit `SOUNDBIAS` that direct boot sets |

## Known limits

- The unit has no interpolation, no 10-bit output and no output rate other than 48000 Hz. The
  reference has these as host settings, off by default. Interpolation changes what capture writes
  to memory, so a reference run with it on does not match.
- A 16-bit sample stored at byte 15 of a capture FIFO, after a change from 8 bits, makes the
  flush read a word chosen by the sample, up to word 255. Where the reference reads padding or a
  host pointer this unit reads 0: words 8 to 10 and 26 to 30 for capture 0, and 8 to 12 for
  capture 1. The words above those are the reference's microphone buffer, which is silent here
  and there unless the reference has microphone input. Words 12 and 14 of capture 0 are capture
  1's control and timer reload. The reference never writes the bytes above them, and they are 0
  here.
- A channel in manual mode whose length is shortened below its read position reads 2^30 words,
  as the reference does. The constructed cases run this with a source below 0x4000, where no
  word comes from the bus.
- A constructed combination that the seed does not draw is untested.
- The instruction counts need `perf_event_open`. The reference's counts include the cost of
  refcore's observing hooks.
