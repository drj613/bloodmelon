#!/bin/sh
# unchecked.sh OUT: builds the core from a copy of core/ with CHECKED false, so that
# it records no calls. Such a build runs only programs that stay inside the written parts.
set -eu
[ $# -eq 1 ] || { echo "usage: unchecked.sh OUT" >&2; exit 2; }
core=$(dirname "$(dirname "$(realpath "$0")")")
out=$(realpath -m "$1")
copy=$(mktemp -d)
trap 'rm -r "$copy"' EXIT
cp "$core/workspace.blood" "$copy"
for package in geometry nds render2d render3d; do
    mkdir "$copy/$package"
    cp "$core/$package"/*.blood "$copy/$package"
done
sed -i 's/^pub const CHECKED: bool = true$/pub const CHECKED: bool = false/' "$copy/nds/checked.blood"
grep -qx 'pub const CHECKED: bool = false' "$copy/nds/checked.blood"
cd "$copy/nds"
BLOOD_QUERY_V2_COLD=1 blood build --release --lto thin -o "$out" .
