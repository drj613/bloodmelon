#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# gate.sh WORK MELONDS: builds the generator and the checker under WORK, compares the
# constructed stream, then checks that each planted error is caught.
set -eu
[ $# -eq 2 ] || { echo "usage: gate.sh WORK MELONDS" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
work=$(cd "$1" && pwd)
melonds=$(cd "$2" && pwd)

cmake -S "$here" -B "$work/iovec" -DMELONDS_SRC="$melonds" </dev/null >"$work/cmake.log" 2>&1 ||
    { cat "$work/cmake.log" >&2; exit 1; }
cmake --build "$work/iovec" -j2 </dev/null >"$work/build.log" 2>&1 ||
    { tail -n 30 "$work/build.log" >&2; exit 1; }
"$work/iovec/iovec" vectors "$work/io.bin"
python3 "$here/run.py" --work "$work/check" --melonds "$melonds" "$work/io.bin"
python3 "$here/plants.py" --work "$work/plants" --melonds "$melonds" "$work/io.bin"
rm "$work/io.bin"
