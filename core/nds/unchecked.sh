#!/bin/sh
# unchecked.sh OUT: builds the core from a copy of this directory with CHECKED false, so that
# it records no calls. Such a build runs only programs that stay inside the written parts.
set -eu
[ $# -eq 1 ] || { echo "usage: unchecked.sh OUT" >&2; exit 2; }
src=$(dirname "$(realpath "$0")")
out=$(realpath -m "$1")
copy=$(mktemp -d)
trap 'rm -r "$copy"' EXIT
cp "$src"/*.blood "$copy"
sed -i 's/^pub const CHECKED: bool = true$/pub const CHECKED: bool = false/' "$copy/checked.blood"
grep -qx 'pub const CHECKED: bool = false' "$copy/checked.blood"
cd "$copy"
BLOOD_QUERY_V2_COLD=1 blood build --release --lto thin -o "$out" .
