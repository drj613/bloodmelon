#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the GBE+ NDS test ROMs (github.com/shonumi/gbe-plus-nds-tests, GPL-2.0-or-later)
# with clang and ld.lld, without devkitARM or ndstool. See README.md.
#
#   build-gbe.sh SOURCE_CHECKOUT OUTPUT_DIR
#
# Writes OUTPUT_DIR/gbe-{math,memory,dma,irq,thumb}.nds. The checkout is only read.
# The Timer ROM is not built: its common.s defines three labels twice.
set -euo pipefail

[[ $# == 2 ]] || { echo "usage: build-gbe.sh SOURCE_CHECKOUT OUTPUT_DIR" >&2; exit 2; }
src=$(realpath -- "$1")/src/ARM9
mkdir -p "$2"
out=$(realpath -- "$2")
work=$(mktemp -d)
trap 'find "$work" -depth -delete' EXIT

# assemble TARGET CPU SOURCE OBJECT: run from the source's directory for its relative includes
assemble() {
    (cd "$(dirname "$3")" && clang --target="$1-none-eabi" -mcpu="$2" -c -x assembler "$(basename "$3")" -o "$4")
}

# 32-bit little-endian words
words() {
    local v
    for v; do
        printf "\\x$(printf %02x $((v & 255)))\\x$(printf %02x $((v >> 8 & 255)))"
        printf "\\x$(printf %02x $((v >> 16 & 255)))\\x$(printf %02x $((v >> 24 & 255)))"
    done
}

zeros() { head -c "$1" /dev/zero; }

# Stand-in for the part of devkitARM's ARM9 startup code the tests rely on. A direct boot
# leaves DTCM, and the stacks in it, at 0x03000000, on top of the shared WRAM that
# Memory test "ARM9 SHARED WRAM" reads and writes. Move both out of the way.
cat >"$work/crt9.s" <<'EOS'
    .arm
    .global _start
_start:
    ldr r0, =0x0B00000A             @ DTCM: 16 KB at 0x0B000000
    mcr p15, 0, r0, c9, c1, 0
    msr cpsr_c, #0xD3               @ supervisor
    ldr sp, =0x0B003FC0
    msr cpsr_c, #0xD2               @ IRQ
    ldr sp, =0x0B003F80
    msr cpsr_c, #0xDF               @ system
    ldr sp, =0x0B003E00
    b main
EOS
clang --target=armv5te-none-eabi -mcpu=arm946e-s -c -x assembler "$work/crt9.s" -o "$work/crt9.o"

for name in Math Memory DMA IRQ THUMB; do
    lower=${name,,}
    d=$work/$lower
    mkdir -p "$d/source" "$d/data"
    cp "$src/$name/source/"*.s "$d/source/"
    cp "$src/$name/data/allfont.bin" "$d/data/"

    # "ldr r1, =#0x4000280" is accepted by GNU as; clang wants it without the '#'.
    sed -i 's/=#/=/g' "$d/source/"*.s

    # The THUMB ROM uses GNU's pre-UAL Thumb syntax. Rewrite only the lines clang rejects,
    # to the encodings GNU as picks: "mov rd, rs" between low registers is "adds rd, rs, #0".
    if [[ $name == THUMB ]]; then
        errors=$(cd "$d/source" && clang --target=armv5te-none-eabi -mcpu=arm946e-s -c -x assembler \
            arm9_thumb_test-ds.s -o /dev/null 2>&1 || true)
        while IFS=: read -r _ line _; do
            sed -i -E "${line}s/^([[:space:]]*)mov([[:space:]]+r[0-7],[[:space:]]*#)/\\1movs\\2/
                       ${line}s/^([[:space:]]*)(lsl|lsr)([[:space:]])/\\1\\2s\\3/
                       ${line}s/^([[:space:]]*)mov([[:space:]]+r[0-7]),[[:space:]]*(r[0-7])[[:space:]]*$/\\1adds\\2, \\3, #0/" \
                "$d/source/test_1.s"
        done < <(grep -E '^\.\./source/test_1\.s:[0-9]+:[0-9]+: error' <<<"$errors")
    fi

    assemble armv5te arm946e-s "$d/source/arm9_${lower}_test-ds.s" "$d/arm9.o"
    assemble armv4t arm7tdmi "$d/source/arm9_${lower}_test-arm7.s" "$d/arm7.o"
    for cpu in 9 7; do
        if [[ $cpu == 9 ]]; then
            base=0x02000000 entry=_start objects=("$work/crt9.o" "$d/arm9.o")
        else
            base=0x02380000 entry=arm7_main objects=("$d/arm7.o")
        fi
        ld.lld -Ttext=$base -e $entry "${objects[@]}" -o "$d/arm$cpu.elf"
        ld.lld -Ttext=$base -e $entry --oformat=binary "${objects[@]}" -o "$d/arm$cpu.bin"
        truncate -s %512 "$d/arm$cpu.bin"
    done

    entry9=$(od -An -tu4 -j24 -N4 "$d/arm9.elf" | tr -d ' ')
    entry7=$(od -An -tu4 -j24 -N4 "$d/arm7.elf" | tr -d ' ')
    size9=$(stat -c %s "$d/arm9.bin")
    size7=$(stat -c %s "$d/arm7.bin")
    # A 0x200-byte cartridge header, then the two binaries. Only the fields a direct boot
    # reads are filled: title, game code, and offset/entry/address/size for each CPU.
    {
        printf 'GBETEST\0\0\0\0\0####'
        zeros 16
        words 0x200 "$entry9" 0x02000000 "$size9"
        words $((0x200 + size9)) "$entry7" 0x02380000 "$size7"
        zeros 64
        words $((0x200 + size9 + size7)) 0x200
        zeros 376
        cat "$d/arm9.bin" "$d/arm7.bin"
    } >"$out/gbe-$lower.nds"
    echo "built gbe-$lower.nds"
done
