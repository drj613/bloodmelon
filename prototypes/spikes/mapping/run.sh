#!/usr/bin/env bash
# Builds the spike in a throwaway directory and runs every check and measurement.
# Needs about 0.5 GB of RAM.
#   ./run.sh [SCRATCH_DIR]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$(mktemp -d)}
mkdir -p "$out/src"
cp "$here"/*.blood "$out/src/"
cd "$out/src"
BLOOD_QUERY_V2_COLD=1 BLOOD_JOBS=${BLOOD_JOBS:-2} blood build --release --lto thin -o "$out/mapping"
cd "$out"
head -c 67108864 /dev/urandom > rom.bin     # a 64 MiB "ROM"
head -c 4194304 /dev/urandom > base.bin     # 4 MiB of "main RAM"
export BLOOD_THREADS=2

echo "== instructions per access (20,000,000 steps; rw = one load and one store per step, ro = one load)"
./mapping ins rom.bin | awk '{ split($2, i, "="); split($3, s, "="); printf "%s  per_step=%.2f  %s  %s\n", $1, i[2] / s[2], $4, $5 }'

echo "== a mapping passed with the wrong length must trap"
rc=0; ./mapping trap 2>&1 | grep -E 'ran|blood trap' || rc=$?
echo "exit status of the pipeline: $rc"

echo "== branch, freeze, fault and restore times"
./mapping cost

echo "== processes holding a 64 MiB ROM and 4 MiB of RAM with 128 pages written (kB, summed)"
for kind in none map copy; do
    for k in 1 2 6; do
        dir=$(mktemp -d "$out/p.XXXXXX")
        pids=()
        for _ in $(seq "$k"); do
            ./mapping proc "$kind" "$dir" rom.bin base.bin > /dev/null &
            pids+=($!)
        done
        for _ in $(seq 600); do
            [ "$(find "$dir" -name 'ready.*' | wc -l)" -ge "$k" ] && break
            sleep 0.1
        done
        ready=$(find "$dir" -name 'ready.*' | wc -l)
        for p in "${pids[@]}"; do cat "/proc/$p/smaps_rollup"; done |
            awk -v kind="$kind" -v k="$k" -v ready="$ready" '
                /^Rss:/ { r += $2 } /^Pss:/ { p += $2 } /^Private_Dirty:/ { d += $2 }
                END { printf "%s processes=%d ready=%d rss=%d pss=%d private_dirty=%d\n", kind, k, ready, r, p, d }'
        touch "$dir/go"
        wait "${pids[@]}"
    done
done

echo "== branches in one process, 128 pages written in each and all pages read"
for kind in cow copy; do
    for k in 0 1 8 32; do ./mapping branches "$kind" "$k"; done
done
