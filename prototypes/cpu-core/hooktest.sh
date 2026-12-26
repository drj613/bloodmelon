#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# usage: hooktest.sh BINARY CASES OUTDIR
# Replays each case with hooks on addresses its trace ran, printing every stop, and checks the
# stops against the trace; then again three times adding and removing hooks while stopped.
# CASES has one line a case: STATE LOG REF BIOS TRACE TRACEFRAMES BENCHFRAMES
#   LOG replayed from STATE gives REF; TRACE is `refcore trace --text` of the first
#   TRACEFRAMES frames; BENCHFRAMES is for hooktime.py. For core/nds, LOG is a boundary
#   stream and REF the hashes `refcore run --stream` wrote beside it.
set -eu
H=$(cd "$(dirname "$0")" && pwd)
BIN=$1 CASES=$2 O=$3
mkdir -p "$O"
n=0
status=0
while read -r state log ref bios trace frames _; do
    n=$((n + 1))
    python3 -I -B "$H/hookcheck.py" spec "$trace" "$O/$n.spec" > /dev/null
    for seed in 0 1 2 3; do
        extra=
        [ $seed = 0 ] || extra="--churn $seed"
        "$BIN" replay "$state" "$log" "$frames" "$bios" --hooks "$O/$n.spec" --print-hits $extra \
            > "$O/$n.tsv" 2> "$O/$n.stops" < /dev/null || {
                echo "case $n: exit $?"
                status=1
            }
        same=same
        python3 -I -B "$H/hookcheck.py" same "$ref" "$O/$n.tsv" "$frames" || {
            same=DIFFERS
            status=1
        }
        result=$(python3 -I -B "$H/hookcheck.py" check "$trace" "$O/$n.spec" "$O/$n.stops") || status=1
        echo "case $n churn $seed: output $same, $result"
    done
done < "$CASES"
exit "$status"
