#!/bin/sh
# unchecked.sh OUT: builds the core from a copy of core/ with CHECKED false, so that
# it records no calls.
set -eu
[ $# -eq 1 ] || { echo "usage: unchecked.sh OUT" >&2; exit 2; }
core=$(dirname "$(dirname "$(realpath "$0")")")
out=$(realpath -m "$1")
copy=$(mktemp -d)
trap 'rm -r "$copy"' EXIT
cp "$core/workspace.blood" "$core/package.blood" "$copy"
for manifest in "$core"/*/package.blood; do
    package=$(dirname "$manifest")
    dest="$copy/$(basename "$package")"
    mkdir "$dest"
    cp "$package"/*.blood "$dest"
done
sed -i 's/^pub const CHECKED: bool = true$/pub const CHECKED: bool = false/' "$copy/nds/checked.blood"
grep -qx 'pub const CHECKED: bool = false' "$copy/nds/checked.blood"
cd "$copy/nds"
blood build --release --lto thin -o "$out" .
