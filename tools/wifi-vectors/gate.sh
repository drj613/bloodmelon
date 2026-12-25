#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# The whole check of the Wi-Fi unit: builds the reference generator, records the
# vectors, shows what they reach, compares, plants errors, runs blood-check and
# counts instructions against the reference. Exits 1 when a step fails.
#
#   gate.sh WORK MELONDS [STREAM STATE]...
#
# WORK is a scratch directory, MELONDS the reference source tree. Each STREAM is
# a `refcore run --stream` recording and STATE the savestate it starts from.
set -u
if [ $# -lt 2 ] || [ $(($# % 2)) -ne 0 ]; then
    echo "usage: gate.sh WORK MELONDS [STREAM STATE]..." >&2
    exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
work=$(realpath -m "$1")
melonds=$(realpath "$2") || exit 2
shift 2
mkdir -p "$work/vec" || exit 2
failed=

step() { printf '\n== %s\n' "$1"; }
fail() { failed="$failed $1;"; }
build() {
    cmake -S "$here" -B "$work/build" --log-level=WARNING -DMELONDS_SRC="$melonds" \
        -DWIFIVEC_COVERAGE="$1" </dev/null >"$work/cmake.log" 2>&1 &&
    cmake --build "$work/build" -j2 --target wifivec </dev/null >"$work/make.log" 2>&1 || {
        grep -m30 -i 'error' "$work/make.log" "$work/cmake.log"
        echo "gate failed: the generator does not build (logs in $work)"
        exit 1
    }
}

step "reference generator"
build ON
wifivec="$work/build/wifivec"
python3 "$here/cover.py" --build "$work/build" --reset || exit 1

step "vectors"
rm -f "$work"/vec/*.vec
timeout 300 "$wifivec" cases "$work/vec/cases.vec" || exit 1
timeout 300 "$wifivec" pair "$work/vec/pair.vec" || exit 1
n=0
while [ $# -ge 2 ]; do
    n=$((n + 1))
    timeout 300 "$wifivec" stream "$work/vec/stream$n.vec" --stream "$(realpath "$1")" --state "$(realpath "$2")" || fail "stream $n"
    shift 2
done

step "what they reach"
python3 "$here/cover.py" --build "$work/build" "$work"/vec/*.vec || fail coverage

step "compare"
python3 "$here/run.py" --work "$work/check" "$work"/vec/*.vec || fail compare

step "planted errors"
python3 "$here/plant.py" --work "$work/plants" "$work/vec/cases.vec" "$work/vec/pair.vec" || fail "planted errors"

step "blood-check --strict"
mkdir -p "$work/blood-check"
cp "$here"/../blood-check/*.blood "$work/blood-check/"
if (cd "$work/blood-check" && blood build --release -o "$work/blood-check.bin" </dev/null); then
    "$work/blood-check.bin" --strict "$here"/../../core/nds/wifi*.blood "$here"/check/*.blood || fail blood-check
else
    fail blood-check
fi

step "speed"
build OFF
timeout 300 "$wifivec" benchcases "$work/bench.vec" || exit 1
echo "reference:"
timeout 300 "$wifivec" bench "$work/bench.vec" || fail speed
echo "Blood:"
timeout 300 "$work/check/wificheck" --bench "$work/bench.vec" || fail speed

if [ -n "$failed" ]; then
    printf '\ngate failed:%s\n' "$failed"
    exit 1
fi
printf '\ngate passed\n'
