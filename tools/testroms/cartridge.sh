# SPDX-License-Identifier: GPL-3.0-or-later
# How build-gbe.sh and build-arm7wrestler.sh write a ROM. Sourced by both.

# 32-bit little-endian words
words() {
    local v
    for v; do
        printf "\\x$(printf %02x $((v & 255)))\\x$(printf %02x $((v >> 8 & 255)))"
        printf "\\x$(printf %02x $((v >> 16 & 255)))\\x$(printf %02x $((v >> 24 & 255)))"
    done
}

zeros() { head -c "$1" /dev/zero; }

# cartridge TITLE DIR ADDRESS9 ADDRESS7: a 0x200-byte header, then DIR/arm9.bin and
# DIR/arm7.bin. Only the fields a direct boot reads are filled: title, game code, and
# offset/entry/address/size for each CPU, with the entries of DIR/arm9.elf and DIR/arm7.elf.
cartridge() {
    local entry9 entry7 size9 size7
    entry9=$(od -An -tu4 -j24 -N4 "$2/arm9.elf" | tr -d ' ')
    entry7=$(od -An -tu4 -j24 -N4 "$2/arm7.elf" | tr -d ' ')
    size9=$(stat -c %s "$2/arm9.bin")
    size7=$(stat -c %s "$2/arm7.bin")
    printf %s "$1"
    zeros $((12 - ${#1}))
    printf '####'
    zeros 16
    words 0x200 "$entry9" "$3" "$size9"
    words $((0x200 + size9)) "$entry7" "$4" "$size7"
    zeros 64
    words $((0x200 + size9 + size7)) 0x200
    zeros 376
    cat "$2/arm9.bin" "$2/arm7.bin"
}
