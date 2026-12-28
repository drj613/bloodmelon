# core/recorder

Records a run into a [capture file](../capture/README.md) while it runs. The caller drives the
console with `observe`. After each frame the recorder writes what `observe` collected and
empties it. The writer keeps one 24-byte index entry for each segment for the file footer.
`bloodmelon run` uses it for a request with [`record`](../README.md#recording-a-run).

```sh
blood test          # needs no game
```

## Use

```blood
recorder.switch_on(q, mut sys)                             // before the boot or the load
let r: recorder.Recorder = recorder.Recorder.new(q, id)?   // when the console is loaded
observe.prepare(q, mut sys, mut ar, mut out)?
r.start(q)?                                                // makes the file

// Each frame:
observe.begin_frame(q, frame, mut feed, mut sys, mut ar)?
r.begin(q, frame, mut sys, mut out)?
...                                                        // nds.run and observe.take_stop
let goes_on: bool = observe.end_frame(q, frame, sys, ar, mut out)
r.add(q, frame, hash, sys, ar, mut out)?                   // also when goes_on is false

// At the end, whatever ended the run:
let recorded: str = r.finish(q, mid_frame, mut sys, ar, mut out)
```

Hand a failure of the run to `out.fail_with` before `finish`, which writes the reason into the
file. `mid_frame` says that the run stopped inside a frame. `finish` returns a JSON object with
the member `recorded` for the answer. An error of the file goes into `out` too, unless the run
has failed already.

A request without `record` can go through the same calls. They do nothing. `Recorder.none()` is
for a console whose runs cannot be recorded, and its `start` refuses a request that asks for it.

## What the 2D engines read

`GpuMedia` records what the 2D engines read for each line, for a request with
[`media.gpu`](../README.md#what-the-2d-engines-read), into a folder in the format of
[core/gpu_media](../gpu_media/README.md). It needs no recorder beside it.

```blood
let g: recorder.GpuMedia = recorder.GpuMedia.new(q)
observe.prepare(q, mut sys, mut ar, mut out)?
g.start()?                                                 // makes the folder

// Each frame:
observe.begin_frame(q, frame, mut feed, mut sys, mut ar)?
g.begin(q, frame, mut sys)
loop {
    let stop: nds.Stopped = nds.run(mut c9, mut c7, mut sys, mut ar)
    if g.take_stop(q, frame, stop, mut sys, ar) { continue }
    if observe.take_stop(q, frame, stop, mut feed, mut c9, mut c7, mut sys, mut ar, mut out)? { break }
}
let goes_on: bool = observe.end_frame(q, frame, sys, ar, mut out)
g.end_frame(q, frame, mut sys, ar)?                        // also when goes_on is false

// At the end, whatever ended the run:
let made: str = g.finish(mut sys, mut out)
```

It uses `sys.host.until` to stop the console at each line's events, so the caller cannot use
that too. A stop there changes nothing in the run. `finish` returns an object with the member
`gpu_media` when it observed at least one frame. It reports a line error at the end of
the frame so the session can continue. On a recording error or with no observed frames
it removes the folder and returns `{}`. A later export error leaves the completed files. Without
`media.gpu` all of these return at once, and the console never stops for them.

## What the file holds

| Part | Content |
|---|---|
| `build`, `rom`, `state` | The hashes in `observe.Identity` |
| `options` | The request as JSON, with hashes for `bios` and `save` and without `state`, `rom` and the name of the file. `sprite_lines` identifies the prepared lines when a restore kept them. A standalone `sprite_prelude` includes the preceding inputs |
| Inputs | The schedule in `options`, with the input used in each stored frame. The separate expanded script is empty. |
| Frame number | The console's own counter after the frame: `console_frame` in the answer, plus the frame of the run, plus 1 |
| Frame clocks | The system clock before and after the frame |
| Screens | With `pictures`, both as the frame left them |
| Sound | With `sound`, the sample held at the start of the requested range in the `audio:held` attachment, then each mix with its clock and period before resampling |
| Watch N | Trace N, counted from 0: its bytes, the address they are at, and the address and value of each pointer read on the way |

A watch declares the address and offsets of its trace when that is a chain of pointers. For
another expression, such as `[a]+[b]@u16`, it declares address 0, and each frame has the address
and the pointers all the same. A trace without a type is its value as 4 bytes.

A table is there when the request asks for it. `lag` is always there. Every row has the CPU and
a clock. For a walk, `lag` and `state` that is the clock at the end of the frame.

| Table | A row for each | Columns |
|---|---|---|
| `hits` | Hit of a break | `break` (its place in the request), `i`, `ran`, `cpsr`, `r0` to `r15`, then each name that any break captures |
| `writes` | Watched write | `watch` (its place), `i`, `writer`, `pc`, `addr`, `size`, `value`, `old`, `arm9_clock`, `arm7_clock` |
| `walks` | Walk and frame | `walk` (its place), `count`, `end`, `why`, `fault` |
| `walk:NAME` | Entry of the walk and frame | `i`, `at`, then its fields |
| `lag` | Frame that did not read the keys | `count`, the console's lag counter |
| `state` | Frame, with `hashes` | `hash` |

- `i` in `hits` and `writes` numbers both together from 0 in the order they happened.
- `writer` is 0 for the ARM9, 1 for the ARM7, 2 to 9 for a DMA channel, 10 for sound capture.
- `end` is 0 for the end of the list, 1 for `max`, 2 for a cycle and 3 for a broken walk. Then
  `why` is 1 for a null pointer, 2 for an address with nothing behind it and 3 for a register,
  and `fault` is the address.
- 4294967296 is a number that could not be read or that the row does not have: a name the break
  does not capture, the `pc` of a writer that is no CPU, the `old` value of a register. Other
  numbers are the bits in memory, so a `s8` of -1 is 255.
- A `hex:N` value has no bytes when one of them could not be read.

## Guarantees

- The recorder makes a new file and never writes to one that is there. A run that cannot start,
  because a file is missing or an `expect` is false, leaves none.
- Every frame from `from` on, every hit and every watched write is in the file, or the run ends
  with an error that names the frame.
- A run that fails still ends its file, with the reason in it. When it stopped inside a frame,
  that frame is the last one: its clocks, sound, hits and writes up to the stop, the traces at
  the stop, and the screens of the frame before. It has no walks.
- After a write that failed the recorder writes nothing more. The file reads up to its last
  whole segment, and `recorded` says how many frames that is. The reply counts all hits and
  writes it saw. Its `stored` and `more` counts refer only to the readable prefix. Inline
  rows can still show the last frame of the run when the file ends earlier.
- A client stop leaves a complete file with the reason in `error`. Reaching `until` leaves
  that string empty. A final PNG export runs after the recorder closes the file.
- The file names no path of the machine it was made on.
- Looking changes nothing: the console runs the same frames with and without a recorder.
  Without `pictures` it draws nothing, and without `sound` it keeps no sample.

## Limits

- One frame holds at most 64 MiB, about 390,000 hits.
- A trace holds at most 4096 bytes. The breaks capture at most 236 names. There are at most 64
  tables, one for each walk and up to five others.
- A name is one column of `hits`, so breaks that share a name must all capture a number or all
  capture bytes. No capture can be called `break`.
- A killed run loses at most the last 64 frames.
- With `pictures` the frames before `from` are drawn too.
- The file does not say why a value could not be read. The last pointer of a watch shows it.
- The values of `at_load` and the counts of a break's `write` are in the answer only.
- The file does not hold the savestate, only its hash.
