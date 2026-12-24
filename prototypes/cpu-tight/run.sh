#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# usage: run.sh OUTDIR [plants]
# Builds lines A and B with branches kept inside 32-byte blocks, runs the checks that need no
# recorded data, and, when the variables below are set, the replay, vectors and timings.
#   KIT      directory with exactp.sh (BINARY JOBS) and meas.sh (BINARY... REPS as KIT takes it)
#   VECTORS  directory with c2.bin and c4.bin from tools/cpufuzz
# `plants` also builds each planted error and shows a check failing on it.
set -eu
H=$(cd "$(dirname "$0")" && pwd)
O=${1:?usage: run.sh OUTDIR [plants]}
mkdir -p "$O"
O=$(cd "$O" && pwd)

build() {   # TAG make.py-arguments...
    local t=$1; shift
    python3 -B "$H/make.py" "$O/v-$t" "$@"
    (cd "$O/v-$t" && BLOOD_CC="$H/jcc-clang" BLOOD_QUERY_V2_COLD=1 BLOOD_JOBS=2 \
        nice -n 19 blood build --release --lto thin -o "$O/$t" > "$O/$t.log" 2>&1) || { cat "$O/$t.log"; exit 1; }
}

smc() {   # REF BIN
    TMPDIR="$O" nice -n 19 python3 -I "$H/../cpu-decoded/smc.py" "$1" "$2" --random 400 2>/dev/null | tail -1
}

differential() {   # BIN
    for s in 1 2 3; do nice -n 19 "$1" tlbtest $s 400000 || return 1; done
}

A="--lean al,window --data"
B="--data --inline-data"
build ref --lean none
build ref-untraced --lean none --untraced
build a $A
build b $B
build b-untraced $B --untraced

for t in a b; do
    echo "== $t"
    echo "self-modifying programs, traced loop: $(smc "$O/ref" "$O/$t")"
    differential "$O/$t" > "$O/$t.diff" 2>&1 && echo "translation cache, blocks, jumps: agree" || { tail -3 "$O/$t.diff"; exit 1; }
    if [ -n "${KIT:-}" ]; then "$KIT/exactp.sh" "$O/$t" 3; fi
    if [ -n "${VECTORS:-}" ]; then for f in c2 c4; do "$O/$t" vectors "$VECTORS/$f.bin" | tail -1; done; fi
done
echo "self-modifying programs, untraced loop of b: $(smc "$O/ref-untraced" "$O/b-untraced")"
for s in 1 2 3; do "$O/a" wintest $s 5000; done

if [ "${2:-}" = plants ]; then
    echo "== planted errors: each line must report a difference or a failure"
    build p-no-mark --plant no_mark
    echo "no_mark: $(smc "$O/ref" "$O/p-no-mark" || true)"
    build p-warm $B --plant warm_code
    echo "warm_code: $(smc "$O/ref" "$O/p-warm" || true)"
    build p-link7 $B --plant stale_link7
    if [ -n "${VECTORS:-}" ]; then echo "stale_link7: $("$O/p-link7" vectors "$VECTORS/c2.bin" | tail -1 || true)"; fi
    for m in dtcm pu wram; do
        build p-$m $A --plant stale_$m
        if differential "$O/p-$m" > "$O/p-$m.diff" 2>&1; then echo "stale_$m NOT CAUGHT"; else echo "stale_$m: $(grep -a differs "$O/p-$m.diff" | head -1)"; fi
    done
    build p-window $A --plant stale_window
    if "$O/p-window" wintest 1 5000 > "$O/p-window.out" 2>&1; then echo "stale_window NOT CAUGHT"; else echo "stale_window: $(tail -1 "$O/p-window.out")"; fi
fi

if [ -n "${KIT:-}" ]; then
    echo "== timings (only worth reading on an idle machine)"
    "$KIT/meas.sh" "$O/a" 3 2>/dev/null
    "$KIT/meas.sh" "$O/b" 3 2>/dev/null
fi
