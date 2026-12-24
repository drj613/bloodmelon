#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# usage: run.sh OUTDIR [TAG...]
# Builds each layout (TAG: a b1 b1q b bq d dq e; q = lengths stated at the entry only; h after
# them = with execute hooks, e.g. eh) and runs the checks that need no recorded data and
# blood-check. With these set, the rest too:
#   KIT      directory with exactp.sh (BINARY JOBS) and meas.sh (BINARY REPS)
#   VECTORS  directory with c2.bin and c4.bin from tools/cpufuzz
#   ROUNDS   timing rounds (needs KIT): each round times every TAG once, in turn
#   CONTROL  a binary timed in every round beside them
# For a tag with hooks:
#   HOOKCASES  cases for hooktest.sh (every stop against a reference trace) and, with ROUNDS,
#              hooktime.py; then also the recorded replays under hooks (needs KIT)
#   PLANTS=1   the three planted missed invalidations and the `--rederive` control (needs KIT)
# Nothing else should be running during the timing rounds.
set -eu
H=$(cd "$(dirname "$0")" && pwd)
O=${1:?usage: run.sh OUTDIR [TAG...]}
shift
mkdir -p "$O"
O=$(cd "$O" && pwd)
TAGS=${*:-a b1 b1q b bq d dq e}

build() {   # TAG GENERATOR arguments...
    local t=$1 gen=$2; shift 2
    python3 -B "$gen" "$O/v-$t" "$@"
    (cd "$O/v-$t" && BLOOD_QUERY_V2_COLD=1 BLOOD_JOBS=2 \
        nice -n 19 blood build --release --lto thin -o "$O/$t" > "$O/$t.log" 2>&1) || { cat "$O/$t.log"; exit 1; }
}

build ref "$H/../cpu-tight/make.py" --lean none
mkdir -p "$O/bc-src"
cp "$H/../../tools/blood-check"/*.blood "$O/bc-src/"
(cd "$O/bc-src" && BLOOD_QUERY_V2_COLD=1 BLOOD_JOBS=2 \
    nice -n 19 blood build --release -o "$O/blood-check" . > "$O/blood-check.log" 2>&1) || { cat "$O/blood-check.log"; exit 1; }
for t in $TAGS; do
    layout=$t requires=every extra=
    case $t in *h) layout=${t%h} extra=--hooks ;; esac
    case $layout in *q) layout=${layout%q} requires=entry ;; esac
    build "$t" "$H/make.py" --layout "$layout" --requires $requires $extra
    [ -z "$extra" ] || build "$t.oracle" "$H/make.py" --layout "$layout" --requires $requires --oracle
done

for t in $TAGS; do
    echo "== $t"
    "$O/$t" sizes
    echo "self-modifying programs: $(TMPDIR="$O" nice -n 19 python3 -I "$H/../cpu-decoded/smc.py" "$O/ref" "$O/$t" --random 400 2>/dev/null | tail -1)"
    for s in 1 2 3; do nice -n 19 "$O/$t" tlbtest $s 400000 > "$O/$t.tlb$s" 2>&1 || { tail -3 "$O/$t.tlb$s"; exit 1; }; done
    echo "tlbtest 3 seeds: agree"
    for s in 1 2 3; do nice -n 19 "$O/$t" wintest $s 5000 | tail -1; done
    echo "blood-check: $(nice -n 19 "$O/blood-check" --strict "$O/v-$t"/*.blood 2>&1 | tail -1)"
    case $t in *h)
        # the same programs with 128 hooks on each CPU's code, resumed at every stop
        under_hooks() {     # BINARY MESSAGES: how smc.py fares when its `smc` is `hooksmc`
            w=$1.hooked
            printf '#!/bin/sh\nif [ "$1" = smc ]; then shift; exec "%s" hooksmc "$@" 2>>"%s"; fi\n' "$1" "$2" > "$w"
            printf 'exec "%s" "$@"\n' "$1" >> "$w"
            chmod +x "$w"; : > "$2"
            TMPDIR="$O" nice -n 19 python3 -I "$H/../cpu-decoded/smc.py" "$O/ref" "$w" --random 400 2>/dev/null | tail -1
        }
        echo "the same under hooks: $(under_hooks "$O/$t" "$O/$t.stops")"
        awk '{ n++; s += $2 } END { print "  " s " stops in " n " runs" }' "$O/$t.stops"
        # and the build that counts the instructions run at hooked addresses as it records them:
        # each program must stop exactly that often, on each CPU
        echo "the same, hits counted twice: $(under_hooks "$O/$t.oracle" "$O/$t.ran")"
        awk '{ n++; a += $2; b += $3; if ($2 != $5 || $3 != $6) bad++ }
             END { printf "  stops = instructions run at hooked addresses in %d of %d runs; %d ARM9 and %d ARM7 stops\n", n - bad, n, a, b }' "$O/$t.ran"
        wrap() {    # NAME arguments...: the binary with them added, its messages kept
            w=$O/$t.$1; shift
            printf '#!/bin/sh\nexec "%s" "$@" %s 2>>"%s.err"\n' "$O/$t" "$*" "$w" > "$w"
            chmod +x "$w"; : > "$w.err"
        }
        if [ -n "${KIT:-}" ]; then
            for every in 100 30; do
                wrap "rederive$every" "--rederive $every"
                echo "replays, all derived state rebuilt after 1 slice in $every: $("$KIT/exactp.sh" "$O/$t.rederive$every" 3)"
                awk '/^rederived=/ { for (i = 1; i <= NF; i++) { split($i, a, "="); s[a[1]] += a[2] } }
                     END { for (k in s) printf "  %s=%d", k, s[k]; print "" }' "$O/$t.rederive$every.err"
            done
        fi
        if [ -n "${HOOKCASES:-}" ]; then
            "$H/hooktest.sh" "$O/$t" "$HOOKCASES" "$O/$t.cases"
            if [ -n "${KIT:-}" ]; then
                wrap hooks "--hooks $O/$t.cases/1.spec"
                echo "replays with hooks set: $("$KIT/exactp.sh" "$O/$t.hooks" 3)"
                wrap churn "--hooks $O/$t.cases/1.spec --churn 7"
                echo "replays with hooks changed at every stop: $("$KIT/exactp.sh" "$O/$t.churn" 3)"
            fi
        fi ;;
    esac
    if [ -n "${KIT:-}" ]; then "$KIT/exactp.sh" "$O/$t" 3; fi
    if [ -n "${VECTORS:-}" ]; then for f in c2 c4; do nice -n 19 "$O/$t" vectors "$VECTORS/$f.bin" | tail -1; done; fi
done

if [ -n "${PLANTS:-}" ]; then
    for p in stale_dtcm stale_pu stale_window load_time; do
        build "$p" "$H/make.py" --layout e --hooks --plant "$p"
        echo "== planted $p"
        if [ $p != load_time ]; then
            for s in 1 2 3; do
                echo "  tlbtest $s: $(nice -n 19 "$O/$p" tlbtest $s 400000 2>&1 | tail -1)"
                echo "  wintest $s: $(nice -n 19 "$O/$p" wintest $s 5000 2>&1 | tail -1)"
            done
        fi
        printf '#!/bin/sh\nexec "%s" "$@" --rederive 100 2>/dev/null\n' "$O/$p" > "$O/$p.rederive"
        chmod +x "$O/$p.rederive"
        echo "  replays without rederive: $("$KIT/exactp.sh" "$O/$p" 3 | awk '{ n[$2] += $1 } END { for (k in n) printf "%d %s  ", n[k], k }')"
        echo "  replays with rederive:    $("$KIT/exactp.sh" "$O/$p.rederive" 3 | awk '{ n[$2] += $1 } END { for (k in n) printf "%d %s  ", n[k], k }')"
    done
fi

if [ -n "${ROUNDS:-}" ]; then
    echo "== timings: least cycles of $ROUNDS interleaved rounds"
    bins=${CONTROL:-}
    for t in $TAGS; do bins="$bins $O/$t"; done
    for r in $(seq "$ROUNDS"); do
        for b in $bins; do "$KIT/meas.sh" "$b" 1 2>/dev/null | sed "s|^|$r $b |"; done
    done > "$O/rounds.txt"
    python3 -I "$H/rounds.py" "$O/rounds.txt"
    for t in $TAGS; do
        case $t in *h)
            [ -n "${HOOKCASES:-}" ] && python3 -I "$H/hooktime.py" "$HOOKCASES" "$O/$t.time" "$ROUNDS" \
                "plain=$O/${t%h}" ${CONTROL:+"control=$CONTROL"} "HOOKS=$O/$t" ;;
        esac
    done
fi
