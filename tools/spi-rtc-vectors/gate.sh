#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# The whole check of the SPI bus and the clock: the reference's vectors, the
# recorded streams given, the planted errors, blood-check, and instructions
# against the reference.
#
#   gate.sh --melonds DIR --work DIR [--unit DIR] [STATE STREAM]...
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
unit=$root/core/nds
melonds=
work=
while [ $# -gt 0 ]; do
    case $1 in
        --melonds) melonds=$(realpath "$2"); shift 2 ;;
        --work) mkdir -p "$2"; work=$(realpath "$2"); shift 2 ;;
        --unit) unit=$(realpath "$2"); shift 2 ;;
        *) break ;;
    esac
done
if [ -z "$melonds" ] || [ -z "$work" ] || [ $(($# % 2)) -ne 0 ]; then
    echo "usage: gate.sh --melonds DIR --work DIR [--unit DIR] [STATE STREAM]..." >&2
    exit 2
fi

failed=
step() { printf '\n== %s\n' "$1"; }

step "reference recorder"
cmake -S "$here" -B "$work/recorder" --log-level=WARNING -DMELONDS_SRC="$melonds" > "$work/recorder.log" 2>&1 &&
    cmake --build "$work/recorder" --parallel 2 --target spirtcvec >> "$work/recorder.log" 2>&1 ||
    { tail -20 "$work/recorder.log"; exit 1; }
recorder=$work/recorder/spirtcvec

step "constructed vectors"
"$recorder" --out "$work/vectors.bin" --counts "$work/counts.tsv" < /dev/null 2> "$work/recorder.err" ||
    { grep 'spirtcvec:' "$work/recorder.err" || tail -5 "$work/recorder.err"; failed="$failed paths"; }

step "build the checker"
python3 -B -c 'import sys; sys.path.insert(0, sys.argv[1]); import run
from pathlib import Path
run.build(Path(sys.argv[2]), Path(sys.argv[3]))' "$here" "$work/checker" "$unit" < /dev/null
checker=$work/checker/spirtc

step "compare the vectors"
"$checker" vectors "$work/vectors.bin" < /dev/null || failed="$failed vectors"

if [ $# -gt 0 ]; then
    step "compare the streams"
    pairs=$#
    while [ "$pairs" -gt 0 ]; do
        state=$1 stream=$2
        # the savestate may be gzipped
        gzip -dcf "$state" > "$work/state.mln"
        echo "$stream"
        "$checker" stream "$work/state.mln" "$stream" < /dev/null || failed="$failed stream"
        echo "instructions, then the reference's:"
        "$checker" bench "$work/state.mln" "$stream" < /dev/null || failed="$failed bench"
        "$recorder" --bench "$work/state.mln" "$stream" < /dev/null 2> "$work/bench.err" ||
            { tail -5 "$work/bench.err"; failed="$failed bench"; }
        set -- "$@" "$state" "$stream"
        shift 2
        pairs=$((pairs - 2))
    done
fi

step "planted errors"
python3 -B "$here/plant.py" --work "$work/plants" --unit "$unit" "$work/vectors.bin" < /dev/null ||
    failed="$failed plants"

step "blood-check --strict"
rm -rf "$work/blood-check"
mkdir -p "$work/blood-check"
cp "$root"/tools/blood-check/*.blood "$work/blood-check/"
(cd "$work/blood-check" && blood build --release -o "$work/blood-check.bin" < /dev/null)
"$work/blood-check.bin" --strict "$unit"/spi_*.blood "$unit"/firmware*.blood "$unit"/rtc_*.blood "$unit"/mic.blood "$here"/check/*.blood ||
    failed="$failed blood-check"

if [ -n "$failed" ]; then
    printf '\ngate failed:%s\n' "$failed"
    exit 1
fi
printf '\ngate passed\n'
