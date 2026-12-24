#!/usr/bin/env bash
# Builds the spike in a throwaway directory and runs every check and measurement.
#   ./run.sh [SCRATCH_DIR]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$(mktemp -d)}
mkdir -p "$out/src"
cp "$here"/*.blood "$out/src/"
cd "$out/src"
BLOOD_QUERY_V2_COLD=1 BLOOD_JOBS=${BLOOD_JOBS:-2} blood build --release --lto thin -o "$out/pause"
cd "$out"
export BLOOD_THREADS=2
echo "== identical logs, 1000 runs, design-A ordering"
for v in retry deferred threads stack ucontext; do ./pause repeat $v linked 4 1000; done
echo "== negative control: no ordering rule"
./pause repeat free linked 4 1000
echo "== memory"
for v in retry threads stack; do ./pause mem $v; done
echo "== state copied at every block"
./pause save retry 4
./pause save deferred 4
./pause save retry 400
./pause save deferred 400
echo "== longer linked run: all variants must agree"
for v in retry deferred threads stack ucontext; do ./pause run $v linked 400; done
echo "== bare run loop, no wireless writes"
for v in plain retry deferred threads stack ucontext; do ./pause run $v quiet 4000; done
echo "== path that never blocks"
for v in plain retry deferred threads stack ucontext; do ./pause run $v never 4000; done
echo "== every call switches console"
for v in retry deferred threads stack ucontext; do ./pause run $v flat 1000; ./pause run $v pingpong 1000; done
