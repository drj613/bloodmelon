#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# gate.sh WORK MELONDS_SRC [ROM SAVE STATE STREAM]...
#
# The whole check of the cartridge slot: builds the reference generator, draws the
# constructed cases, compares, requires every listed path, plants errors and runs
# blood-check. Each ROM SAVE STATE STREAM group replays one recording.
set -u

usage() {
    echo "usage: gate.sh WORK MELONDS_SRC [ROM SAVE STATE STREAM]..." >&2
    exit 2
}

[ $# -ge 2 ] && [ $((($# - 2) % 4)) -eq 0 ] || usage
here=$(cd -- "$(dirname -- "$0")" && pwd)
mkdir -p "$1" || exit 1
work=$(cd -- "$1" && pwd)
melonds=$(cd -- "$2" && pwd) || exit 1
shift 2
export PYTHONDONTWRITEBYTECODE=1
failed=

step() { printf '\n== %s\n' "$1"; }
fail() { failed="$failed $1"; }

step "reference generator"
cmake -S "$here" -B "$work/generator" --log-level=WARNING -DMELONDS_SRC="$melonds" >/dev/null &&
    cmake --build "$work/generator" --parallel 2 --target cartvec >"$work/generator.log" 2>&1 ||
    { echo "gate.sh: the generator does not build, see $work/generator.log" >&2; exit 1; }

step "constructed cases"
"$work/generator/cartvec" "$work/vectors" 1 >"$work/generator-run.log" 2>&1 </dev/null ||
    { echo "gate.sh: the generator fails, see $work/generator-run.log" >&2; exit 1; }
tail -n 1 "$work/generator-run.log"

step "paths reached"
sed 's/^ *[0-9]*  //' "$work/vectors/paths.txt" | LC_ALL=C sort >"$work/reached.txt"
missing=$(LC_ALL=C sort "$here/paths.txt" | LC_ALL=C comm -23 - "$work/reached.txt")
if [ -n "$missing" ]; then
    printf 'not reached:\n%s\n' "$missing"
    fail paths
else
    echo "all $(wc -l <"$here/paths.txt") listed paths reached"
fi

step "compare"
python3 "$here/run.py" --work "$work/check" insert "$work/vectors/insert" 2>"$work/insert.log" ||
    { grep -v '^  insert [0-9]*\.bin: retail' "$work/insert.log" | tail -n 20; fail insert; }
cases=$(for d in "$work"/vectors/*/; do [ -f "$d/stream.bin" ] && printf '%s\n' "${d%/}"; done)
# shellcheck disable=SC2086 # one word per case; the work path holds no spaces
"$work/check/cartcheck" case $cases </dev/null || fail cases

if [ $# -gt 0 ]; then
    step "recordings"
    while [ $# -gt 0 ]; do
        "$work/check/cartcheck" replay "$1" "$2" "$3" "$4" </dev/null || fail recording
        shift 4
    done
fi

step "planted errors"
python3 "$here/plant.py" --work "$work/plant" "$work/vectors" || fail planted-errors

step "blood-check --strict"
python3 - "$here" "$work" <<'EOF' || fail blood-check
import subprocess, sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
from run import blood_build, sources
here, work = Path(sys.argv[1]), Path(sys.argv[2])
lint = work / "blood-check"
blood_build(sorted((here.parent / "blood-check").glob("?*.blood")), lint / "package",
            ["-o", str(lint / "blood-check")])
files = [str(f) for f in sources() if f.name != "package.blood"]
status = subprocess.run([str(lint / "blood-check"), "--strict", *files]).returncode
print(f"{len(files)} files")
sys.exit(status)
EOF

if [ -n "$failed" ]; then
    printf '\ngate failed:%s\n' "$failed"
    exit 1
fi
printf '\ngate passed\n'
