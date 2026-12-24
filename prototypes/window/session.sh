#!/usr/bin/env bash
# Inside sandbox.sh, under dbus-run-session: start a private PipeWire with a
# null sink and a headless compositor, then run a command against them.
#
#   sandbox.sh dbus-run-session -- session.sh COMMAND [ARGS...]
#
# MONITOR: virtual monitor (sandbox.sh sets 640x800@60).
set -euo pipefail

[ "${WINDOW_SANDBOX:-}" = 1 ] || { echo "session.sh: run me through sandbox.sh" >&2; exit 2; }
# The sandbox's work folder survives between runs; its sockets do not.
rm -f "$XDG_RUNTIME_DIR"/proto-wl "$XDG_RUNTIME_DIR"/proto-wl.lock "$XDG_RUNTIME_DIR"/pipewire-*
logs=$WINDOW_SCRATCH/logs
mkdir -p "$logs"

pipewire > "$logs/pipewire.log" 2>&1 &
wireplumber > "$logs/wireplumber.log" 2>&1 &
mutter --headless --wayland --no-x11 --virtual-monitor "$MONITOR" \
    --wayland-display proto-wl > "$logs/mutter.log" 2>&1 &

for _ in $(seq 100); do
    [ -S "$XDG_RUNTIME_DIR/proto-wl" ] && [ -S "$XDG_RUNTIME_DIR/pipewire-0" ] && break
    sleep 0.1
done
[ -S "$XDG_RUNTIME_DIR/proto-wl" ] || { echo "session.sh: compositor did not start" >&2; cat "$logs/mutter.log" >&2; exit 1; }
export WAYLAND_DISPLAY=proto-wl
pw-cli create-node adapter '{ factory.name=support.null-audio-sink node.name=nullsink node.description=nullsink media.class=Audio/Sink object.linger=true audio.position=[FL,FR] }' \
    > "$logs/nullsink.log" 2>&1 || true

"$@"
