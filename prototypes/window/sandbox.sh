#!/usr/bin/env bash
# Run a command where the real desktop does not exist.
#
#   sandbox.sh COMMAND [ARGS...]
#
# Inside: no /run/user (so no desktop Wayland, D-Bus, PipeWire or Pulse socket),
# no network namespace shared with the host (so no X socket, abstract or not), no
# /dev/snd, /dev/dri or /dev/input, no system bus. The home directory is empty but
# for this folder (read only) and the work folder. Every process started inside
# dies when the command ends.
#
# WINDOW_SCRATCH: work folder, default $XDG_CACHE_HOME/window-proto.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd -P)
scratch=${WINDOW_SCRATCH:-${XDG_CACHE_HOME:-$HOME/.cache}/window-proto}
mkdir -p "$scratch/rt" "$scratch/home"
chmod 700 "$scratch/rt"
scratch=$(cd "$scratch" && pwd -P)

links=()
for d in bin sbin lib lib64; do
    if [ -L "/$d" ]; then links+=(--symlink "usr/$d" "/$d"); fi
done

# WINDOW_GPU=1 adds the GPU's render node (and nothing else of the GPU): a render
# node cannot set a display mode, show a window or read input.
gpu=()
if [ "${WINDOW_GPU:-0}" = 1 ]; then
    for node in /dev/dri/renderD*; do gpu+=(--dev-bind "$node" "$node"); done
    [ -d /run/udev ] && gpu+=(--ro-bind /run/udev /run/udev)
fi

exec bwrap \
    --unshare-all --die-with-parent --new-session \
    --ro-bind /usr /usr "${links[@]}" \
    --ro-bind /etc /etc \
    --ro-bind /sys /sys \
    --proc /proc --dev /dev \
    --tmpfs /tmp --tmpfs /run --tmpfs /var \
    "${gpu[@]}" \
    --tmpfs "$HOME" \
    --ro-bind "$here" "$here" \
    --bind "$scratch" "$scratch" \
    --chdir "$scratch" \
    --clearenv \
    --setenv PATH /usr/bin \
    --setenv HOME "$scratch/home" \
    --setenv XDG_RUNTIME_DIR "$scratch/rt" \
    --setenv LANG C.UTF-8 \
    --setenv WINDOW_SCRATCH "$scratch" \
    --setenv WINDOW_SANDBOX 1 \
    --setenv MONITOR "${MONITOR:-640x800@60}" \
    --setenv WINDOW_GPU "${WINDOW_GPU:-0}" \
    "$@"
