# linkcore

Two consoles in one process, linked by local wireless, with the same result every run. `linkrun`
is the reference for linked play: the core is melonDS, unchanged, and only the `Platform::MP_*`
calls are replaced. It is test tooling.

You supply the melonDS source tree, the ROM, the saves and the input plan. None of them are in
this repository.

## Build

```sh
cmake -S tools/linkcore -B .work/linkcore-build -DMELONDS_SRC=<melonDS tree>
cmake --build .work/linkcore-build -j2
```

`-DMELONDS_BUILD=<refcore build directory>` links the `libcore.a` of that build instead of
compiling the core again. `-DLINKCORE_COUNT=ON`, in a separate build directory, patches a private
copy of the core to count ARM instructions. Needs Linux, GCC, CMake and zlib.
[refcore](../refcore/README.md) gives the core commit and build flags.

## Run

```sh
linkrun --rom game.nds --save0 a.sav --save1 b.sav --input0 in0.txt --input1 in1.txt \
        --frames 6000 --out run1 --save-at 3000:pair1 --shot-every 100
```

`--rom`, `--out` and `--frames` are required.

| Option | Meaning |
|---|---|
| `--save0/1 FILE` | Cart save per console. Read only. |
| `--input0/1 FILE` | Input script per console, one `frame keymask [touch x y]` per line. The key mask is active low. Frames count from boot. |
| `--state0/1 FILE` | Core savestate to start a console from, plain or gzip. |
| `--nick0/1`, `--fw0/1` | Firmware nickname and instance number. The number picks the MAC address. Defaults `P1`, `P2`, 0, 1. |
| `--rtc` | Clock at boot, default `2000-01-01 00:00:00`. |
| `--consoles 1` | One console alone, for baselines. |
| `--save-at F:DIR`, `--load DIR` | Write and continue a pair state. |
| `--shot F,...`, `--shot-every N` | Screens as PNG. |
| `--state-hash N` | Hash each console's whole state every N frames. |
| `--transport stock` | melonDS's own LocalMP with free-running threads paced at 60 frames a second. Not repeatable. |
| `--stock-timeout MS` | LocalMP's host-time timeout, default 25. A large value shows what stock does when no timeout fires. |
| `--frame-bytes` | Put whole frames into the log. |

`scripts/mkinput.py` turns a plan such as `900 * START` or `1300 1 tap 100 80` into the two input
scripts.

The output directory holds:

- `link.jsonl`: a header line with what the trace depends on, then one line per wireless call:
  sequence number `n`, console `c`, that console's count of this call `k`, its name `call`, both
  clocks `t`, both frame numbers `f`, the core's timestamp `us`, the result, and for frames the
  kind, length and XXH64. Receives that find nothing are logged too.
- `c0.tsv`, `c1.tsv`: per frame, the frame number, clock, and hashes of main RAM, video memory,
  Wi-Fi RAM and registers, both screens, the audio sample count and an audio hash. A counting
  build adds ARM9 and ARM7 instructions.
- `c0.audio.raw`, `c0.end.state`, `c0.end.sav`, the same for console 1, and `stats.txt` with call
  counts, waits, timeouts and deadlocks.

## How the consoles are ordered

Each console runs on its own thread, and only the holder of one baton runs. A wireless call
completes when its caller has the smallest ARM7 clock among the consoles that are not blocked;
equal clocks go to console 0. Frame ends give up the baton too, because a console with Wi-Fi off
makes no calls. The queue rules are those of melonDS's LocalMP.

LocalMP gives up on a blocking receive after 25 ms of host time. Here both timeouts are in
emulated time:

| Call | Returns without data when | Option |
|---|---|---|
| `RecvReplies` | a client runs 560190 cycles (one video frame) past the start of the wait, or is itself waiting for the host with nothing queued, or has disconnected | `--reply-deadline` |
| `RecvHostPacket` | the other console runs 33513982 cycles (one second) past the waiting one, or the host disconnects | `--host-timeout` |

The core builds MP acks and default replies in an uninitialised stack buffer, so a few bytes of
their 12-byte header differ between runs. No receiver reads them. `linkrun` zeroes them before it
queues, hashes or logs the frame.

## Pair states

A pair state is both consoles and the transport, taken as one unit. The consoles are not at the
same clock, and the core can only save at a frame boundary, so each console's state dates from
the moment it finished frame F. What the earlier one did on the wireless after that is stored,
and on load it is answered from the record up to the point where the link was. A replayed call
that differs from the record is counted in `replay_mismatches`.

The pair state also holds what the core's savestate leaves out, reading private members without
patching the core (`src/private.h`). The renderer must be the software one.

- the divider and square-root registers and the key register
- the emulated access point's counters
- the audio resampler, without which the samples after a load differ
- the 3D layer drawn for the next frame, without which the first screen after a load differs

It zeroes the padding in the 3D command FIFO, which otherwise holds stack bytes.

## Check a whole session

```sh
python3 tools/linkcore/scripts/prove.py config.json
```

The script requires byte-identical output from three runs, one under CPU load, and identical
logs, frames and audio with another heap fill (end states differ, because the core saves members
it never initialises). It also continues a pair state, adds a key press, swaps the consoles'
roles, runs stock LocalMP and counts instructions. It writes `checks.txt` and `report.json` and
exits 1 if a check fails.

| Config key | Meaning |
|---|---|
| `rom`, `save0`, `save1`, `plan` | Inputs. Paths are relative to the config file. |
| `frames` | Length of the session. |
| `join_pair`, `mid_pair` | Frames at which the first run writes pair states. `join_pair` should be just after joining. |
| `stockjoin_frames`, `stock_timeout_ms` | Where the stock run from `join_pair` stops, and its timeout (default 5000). |
| `change` | One plan line to add. It must not overlap a press in the plan, and it must come after `mid_pair`. |
| `phases` | Named frame ranges for the instruction table. |
| `solo` | Optional `{state, save, frames}` for a single-console baseline. |
| `work`, `results` | Where raw runs and the report go. |
| `shot_every`, `burst_seconds`, `linkrun`, `counting` | Optional. |

## Limits

- Two consoles. The queue rules allow more; the pair state and the scripts do not.
- Built-in FreeBIOS and generated firmware only.
- JIT off.
- Only one console runs at a time, so a linked pair is no faster than two consoles run one after
  the other.
- The emulated-time timeouts are chosen values, not those of a real console's radio.
