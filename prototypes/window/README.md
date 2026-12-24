# Window client prototype

The emulator's window will be a separate program that shows a headless core's picture and sends
input back. This is the smallest version of that pair, built to decide what the window is made
of: Blood's `ui` package, or SDL3 called from Blood through its C interface.

- `producer/` stands in for the core: a 256x384 test picture at 59.8 frames a second. It links
  only the C library.
- `client/` shows the picture at a whole-number scale with SDL3, sends key presses and clicks
  back, and can attach to a producer that is already running. No C or C++ code.
- `common/` is what the two share: frames in shared memory (three slots), 32-byte messages over
  a Unix `SOCK_SEQPACKET` socket in both directions.
- `ui_probe/` asks the `ui` package for a window. On a machine without wgpu-native v29 it builds
  and then fails to open one, which is why there is no `ui` client here.

## Run

    ./run.sh          # build, check, check the meters, short measurements (about 2 minutes)
    ./run.sh full     # repeated measurements
    BLOOD_SRC=/path/to/blood ./run.sh ui

`WINDOW_GPU=1` renders on the GPU instead of in software. Work and output go to
`~/.cache/window-proto` (`WINDOW_SCRATCH` overrides it). Needs Blood 0.0.22, `bwrap`, a `mutter`
that runs headless, PipeWire, WirePlumber, `libSDL3.so.0` and `libwayland-client.so.0`.

## Nothing reaches the desktop

Every program runs inside `sandbox.sh`, a `bwrap` sandbox with no `/run/user`, no host network
namespace (so no X socket) and no sound or input devices. `session.sh` starts a private
compositor, D-Bus and PipeWire with a null sink inside it. `run.sh` first runs `isolation.py`,
which fails unless every connection to a display is refused.

## What the numbers are and are not

The compositor is headless with a virtual 60 Hz monitor, so presentation times are its own, not
a real screen's. Software rendering is not a GPU, and the render node without a display is not a
real desktop session. Key presses are injected through mutter's RemoteDesktop interface.
