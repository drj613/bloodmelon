#!/usr/bin/env bash
# Builds the spike in a throwaway directory, runs every variant with every set of hooks it
# supports, checks each log against the reference, and prints host instructions per guest
# instruction.
#   ./run.sh [SCRATCH_DIR]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$(mktemp -d)}
mkdir -p "$out/src"
cp "$here"/*.blood "$out/src/"
"$here/gen.py" --check
cd "$out/src"
BLOOD_QUERY_V2_COLD=1 BLOOD_JOBS=${BLOOD_JOBS:-2} blood build --release --lto thin -o "$out/hooks"
cd "$out"

exec_scenes="none cold1 cold100 hot break calls until"
watch_scenes="none wcold1 wcold100 whot wpage"
all_scenes="none cold1 cold100 hot break calls until wcold1 wcold100 whot wpage busy"

scenes_of() {
    case $1 in
        base) echo none ;;
        exec-*) echo "$exec_scenes" ;;
        watch-*) echo "$watch_scenes" ;;
        *) echo "$all_scenes" ;;
    esac
}

: > ref.txt
: > runs.txt
for s in $all_scenes; do ./hooks ref "$s" >> ref.txt; done
for v in base exec-flag exec-byte exec-mark watch-flag watch-page watch-table two-loops both; do
    for s in $(scenes_of "$v"); do ./hooks "$v" "$s" >> runs.txt; done
done

awk '
    { delete f; for (i = 3; i <= NF; i++) { split($i, kv, "="); f[kv[1]] = kv[2] } }
    FNR == NR { want[$2] = f["hits"] " " f["stops"] " " f["log"] " " f["state"]; hits[$2] = f["hits"]; next }
    {
        total++
        got = f["hits"] " " f["stops"] " " f["log"] " " f["state"]
        if (got != want[$2]) { bad++; print "DIFFERS from reference: " $0 }
        per[$1, $2] = f["ins"] / f["guest"]; ns[$1, $2] = f["ns"] / f["guest"]
        if (!($1 in seen)) { seen[$1] = 1; variants[++nv] = $1 }
        if (!($2 in sseen)) { sseen[$2] = 1; scenes[++ns_] = $2 }
    }
    END {
        printf "%d runs, %d differ from the reference\n\n", total, bad
        printf "host instructions per guest instruction\n%-9s %7s", "scene", "hits"
        for (v = 1; v <= nv; v++) printf " %11s", variants[v]
        printf "\n"
        for (s = 1; s <= ns_; s++) {
            printf "%-9s %7d", scenes[s], hits[scenes[s]]
            for (v = 1; v <= nv; v++) {
                k = variants[v] SUBSEP scenes[s]
                if (k in per) printf " %11.2f", per[k]; else printf " %11s", "-"
            }
            printf "\n"
        }
        printf "\nnanoseconds per guest instruction (one run each, noisy)\n"
        for (v = 1; v <= nv; v++) printf "%s=%.1f ", variants[v], ns[variants[v], "none"]
        printf "\n"
        exit bad != 0
    }
' ref.txt runs.txt
