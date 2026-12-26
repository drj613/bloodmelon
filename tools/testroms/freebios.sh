#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Writes the BIOS images built into melonDS as files, for an emulator that has none.
#
#   freebios.sh MELONDS_CHECKOUT OUTPUT_DIR
#
# Writes OUTPUT_DIR/bios9.bin and OUTPUT_DIR/bios7.bin. The checkout is only read.
set -euo pipefail

[[ $# == 2 ]] || { echo "usage: freebios.sh MELONDS_CHECKOUT OUTPUT_DIR" >&2; exit 2; }
data=$1/src/FreeBIOS_Data.h
mkdir -p "$2"

# image ARRAY SIZE FILE: the bytes of the array, then zeros up to SIZE
image() {
    local bytes
    bytes=$(sed -n "/^unsigned char $1\[\]/,/^};/p" "$data" | grep -o '0x[0-9a-f][0-9a-f]' | tr -d '\n') ||
        { echo "freebios.sh: no array $1 in $data" >&2; exit 1; }
    printf "${bytes//0x/\\x}" >"$3"
    truncate -s "$2" "$3"
}
image bios_ntr_arm9 4096 "$2/bios9.bin"
image bios_ntr_arm7 16384 "$2/bios7.bin"
