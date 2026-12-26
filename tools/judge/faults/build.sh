#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds one mutated refcore per patch in this directory, reusing the objects of
# an existing hooks build.
#
#   faults/build.sh BUILD_DIR OUT_DIR [PATCH_NAME...]
#
# BUILD_DIR is a refcore CMake build configured with -DREFCORE_HOOKS=ON. Its
# patched core copy is changed in place and restored after each fault. JOBS sets
# the compiler jobs (default: 2, or 1 when the 1-minute load is 10 or more).
set -euo pipefail

[ $# -ge 2 ] || { echo "usage: $0 BUILD_DIR OUT_DIR [PATCH_NAME...]" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
build=$(cd "$1" && pwd)
mkdir -p "$2"
out=$(cd "$2" && pwd)
shift 2
core=$build/melonds-patched
[ -d "$core/src" ] || { echo "$core/src not found: configure BUILD_DIR with -DREFCORE_HOOKS=ON" >&2; exit 2; }

if [ $# -eq 0 ]; then
    set -- "$here"/*.patch
    set -- "${@##*/}"
fi

if [ -z "${JOBS:-}" ]; then
    JOBS=2
    if [ -r /proc/loadavg ] && [ "$(cut -d. -f1 /proc/loadavg)" -ge 10 ]; then JOBS=1; fi
fi

# The ceiling stops git from treating the core copy as part of an outer checkout.
apply() {
    GIT_CEILING_DIRECTORIES=$build git -C "$core" apply "$@"
}

applied=
restore() {
    [ -z "$applied" ] || apply -R "$applied"
    applied=
}
trap restore EXIT

compile() {
    nice -n 19 cmake --build "$build" -j"$JOBS" --target refcore > "$out/$1.log" 2>&1 ||
        { echo "$1: build failed, see $out/$1.log" >&2; exit 1; }
}

# A run that was killed can leave its fault in the tree, and every build made
# from that tree afterwards would silently carry it.
for patch in "$here"/*.patch; do
    if apply -R --check "$patch" 2>/dev/null; then
        echo "removing $(basename "$patch"), left in the tree by an earlier run" >&2
        apply -R "$patch"
    fi
done

# A hooks build changes a few of the same lines as the faults. Check every
# requested patch before spending time compiling any of them.
for name in "$@"; do
    apply --check "$here/${name%.patch}.patch"
done

for name in "$@"; do
    name=${name%.patch}
    start=$SECONDS
    apply "$here/$name.patch"
    applied=$here/$name.patch
    compile "$name"
    cp "$build/refcore" "$out/$name"
    restore
    echo "built $name in $((SECONDS - start))s"
done

compile clean
cp "$build/refcore" "$out/clean"
echo "restored the unmodified build"
