#!/usr/bin/env bash
# Build and measure the window prototype. Nothing reaches the real desktop.
#
#   run.sh          build, check that it works, check the meters, short measurements
#                   (about two minutes)
#   run.sh full     the longer, repeated measurements (about ten minutes a mode)
#   run.sh ui       ask Blood's `ui` package for a window; exit status 2 if it cannot
#                   (needs BLOOD_SRC, the source tree of the installed compiler)
#
# WINDOW_SCRATCH  work and output folder, default ${XDG_CACHE_HOME:-~/.cache}/window-proto
# WINDOW_GPU=1    give the sandbox the GPU render node; default is software rendering
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd -P)
export WINDOW_SCRATCH=${WINDOW_SCRATCH:-${XDG_CACHE_HOME:-$HOME/.cache}/window-proto}
mkdir -p "$WINDOW_SCRATCH/bin" "$WINDOW_SCRATCH/out"
chmod 700 "$WINDOW_SCRATCH"
export WINDOW_SCRATCH=$(cd "$WINDOW_SCRATCH" && pwd -P)
mode=${1:-quick}
export BLOOD_QUERY_V2_COLD=1 BLOOD_JOBS=2

inside() { "$here/sandbox.sh" dbus-run-session -- "$here/session.sh" "$@"; }

if [ "$mode" = ui ]; then
    # `ui` comes from the Blood source tree, so build in a copy of it.
    : "${BLOOD_SRC:?set BLOOD_SRC to the Blood source tree}"
    w=$WINDOW_SCRATCH/ui
    mkdir -p "$w/pkg" "$w/ui_probe"
    for p in abi http image jni objc pty quic schedule tls ui verify vt; do cp -rT --no-preserve=mode "$BLOOD_SRC/pkg/$p" "$w/pkg/$p"; done
    cp "$here"/ui_probe/* "$w/ui_probe/"
    echo 'Workspace { members: ["pkg/**", "ui_probe"] }' > "$w/workspace.blood"
    (cd "$w" && blood build ui_probe.main -o "$WINDOW_SCRATCH/bin/ui-probe")
    inside "$WINDOW_SCRATCH/bin/ui-probe"
    exit
fi

# First show that nothing inside the sandbox can reach the real desktop.
"$here/sandbox.sh" /usr/bin/python3 -I "$here/isolation.py"

# Build in a copy, which keeps compiler caches out of the source folder.
build=$WINDOW_SCRATCH/build
mkdir -p "$build/client/lib"
cp "$here/workspace.blood" "$build/"
for p in common producer client; do mkdir -p "$build/$p"; cp "$here/$p"/*.blood "$build/$p/"; done
# Where only libSDL3.so.0 is installed (no -devel package), give the linker a copy.
if [ ! -e /usr/lib64/libSDL3.so ] && [ ! -e /usr/lib/libSDL3.so ]; then
    sdl=$(ldconfig -p | awk '$1 == "libSDL3.so.0" && !found { print $NF; found = 1 }')
    cp "${sdl:?libSDL3.so.0 is not installed}" "$build/client/lib/libSDL3.so"
fi
for p in producer client; do (cd "$build" && blood build "$p.main" -o "$WINDOW_SCRATCH/bin/$p"); done

driver=(/usr/bin/python3 -I "$here/driver.py" "$WINDOW_SCRATCH/bin" "$WINDOW_SCRATCH/out")
suffix=sw
[ "${WINDOW_GPU:-0}" = 1 ] && suffix=gpu
# Only what the portals and the file system say at start-up and shut-down is dropped.
quiet() {
    grep -v -e '^dbus-daemon' -e xdg-desktop-portal -e fuse -e SpiRegistry -e "connection to the bus" \
        -e "Error reading events from display" -e '^$' || true
}

# Each block is one sandbox session.
if [ "$mode" = quick ]; then
    inside bash -c '
        set -e
        # Audio into the null sink and a virtual gamepad.
        "$WINDOW_SCRATCH/bin/client" --probe "$WINDOW_SCRATCH/out/probe.log" 2> "$WINDOW_SCRATCH/out/probe.err" ||
            { cat "$WINDOW_SCRATCH/out/probe.err"; exit 1; }
        "$@" check --tag '"$suffix"' > "$WINDOW_SCRATCH/out/check-'"$suffix"'.log" ||
            { cat "$WINDOW_SCRATCH/out/check-'"$suffix"'.log"; exit 1; }
        "$@" latency --variants sdl-nodecor --presses 100 --tag quick-'"$suffix"'
        "$@" latency --variants sdl-nodecor --presses 100 --extra "--sleep-ms 20" --tag meter-sleep-'"$suffix"'
        "$@" pacing --variants sdl-nodecor --seconds 8 --extra "--skip-every 10" --tag meter-skip-'"$suffix"'
        "$@" pacing --variants sdl-nodecor --seconds 8 --tag quick-'"$suffix"'
        "$@" cpumem --variants sdl-default,sdl-nodecor,no-window --seconds 4 --idle 2 --tag quick-'"$suffix"'
    ' _ "${driver[@]}" 2>&1 | quiet
    /usr/bin/python3 -I "$here/report.py" "$WINDOW_SCRATCH/out" "$suffix" quick
elif [ "$mode" = full ]; then
    if [ "$suffix" = gpu ]; then variants=sdl-default,sdl-nodecor,sdl-vulkan timing=sdl-default,sdl-nodecor,sdl-vulkan
    else variants=sdl-default,sdl-nodecor,sdl-software timing=sdl-nodecor; fi
    # The check's figures come out in the report; show its output only if it fails.
    inside "${driver[@]}" check --tag "$suffix" > "$WINDOW_SCRATCH/out/check-$suffix.log" 2>&1 ||
        { quiet < "$WINDOW_SCRATCH/out/check-$suffix.log"; exit 1; }
    inside "${driver[@]}" cpumem --variants "$variants,no-window" --rounds 3 --tag "full-$suffix" 2>&1 | quiet
    inside "${driver[@]}" latency --variants "$timing" --rounds 3 --tag "full-$suffix" 2>&1 | quiet
    inside "${driver[@]}" pacing --variants "$timing" --rounds 2 --seconds 30 --tag "full-$suffix" 2>&1 | quiet
    /usr/bin/python3 -I "$here/report.py" "$WINDOW_SCRATCH/out" "$suffix" full
else
    echo "usage: run.sh [quick|full|ui]" >&2
    exit 2
fi
