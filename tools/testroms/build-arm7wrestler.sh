#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds arm7wrestler (github.com/Arisotura/arm7wrestler, no licence stated) with the GNU
# binutils for arm-none-eabi, without devkitARM or ndstool. See README.md.
#
#   build-arm7wrestler.sh SOURCE_CHECKOUT OUTPUT_DIR
#
# Writes OUTPUT_DIR/arm7wrestler.nds. The checkout is only read.
set -euo pipefail

[[ $# == 2 ]] || { echo "usage: build-arm7wrestler.sh SOURCE_CHECKOUT OUTPUT_DIR" >&2; exit 2; }
src=$(realpath -- "$1")
mkdir -p "$2"
out=$(realpath -- "$2")
work=$(mktemp -d)
trap 'find "$work" -depth -delete' EXIT
source "$(dirname "${BASH_SOURCE[0]}")/cartridge.sh"

# Stand-ins for devkitARM's startup code: stacks, and on the ARM9 the VBlank interrupt that
# the program waits for with a BIOS call.
cat >"$work/crt9.s" <<'EOS'
    .arm
    .global _start
_start:
    ldr r0, =0x0B00000A             @ DTCM: 16 KB at 0x0B000000
    mcr p15, 0, r0, c9, c1, 0
    ldr r0, =0x0B003FFC             @ the BIOS calls the handler named here
    ldr r1, =vblank
    str r1, [r0]
    msr cpsr_c, #0xD3               @ supervisor
    ldr sp, =0x0B003FC0
    msr cpsr_c, #0xD2               @ IRQ
    ldr sp, =0x0B003F80
    msr cpsr_c, #0x5F               @ system, interrupts on
    ldr sp, =0x0B003E00
    mov r0, #0x04000000
    mov r1, #8
    strh r1, [r0, #4]               @ DISPSTAT: VBlank interrupt
    mov r1, #1
    str r1, [r0, #0x210]            @ IE
    b main
vblank:
    mov r0, #0x04000000
    mov r1, #1
    str r1, [r0, #0x214]            @ IF
    ldr r0, =0x0B003FF8             @ the flags VBlankIntrWait looks at
    ldr r2, [r0]
    orr r2, r2, r1
    str r2, [r0]
    bx lr
EOS
cat >"$work/crt7.s" <<'EOS'
    .arm
    .global _start
_start:
    mov r0, #0x04000000
    str r0, [r0, #0x208]            @ IME off
    msr cpsr_c, #0xD2               @ IRQ
    ldr sp, =0x0380FF00
    msr cpsr_c, #0xD3               @ supervisor
    ldr sp, =0x0380FE00
    msr cpsr_c, #0x1F               @ system
    ldr sp, =0x0380FD00
    b main
EOS

# assemble SOURCE OBJECT: ARMv5TE for both CPUs, since the ARM7 program tries its instructions.
# No warnings, since it also tests forms that `as` calls unpredictable.
assemble() {
    arm-none-eabi-as -march=armv5te -mthumb-interwork --no-warn -I "$(dirname "$1")" "$1" -o "$work/$2"
}
assemble "$work/crt9.s" crt9.o
assemble "$work/crt7.s" crt7.o
assemble "$src/arm9/source/armwrestler-arm9.s" main9.o
assemble "$src/arm7/source/armwrestler-ds.s" main7.o
assemble "$src/arm7/source/thumbwrestler-ds.s" thumb7.o

# link CPU ADDRESS OBJECT...
link() {
    local cpu=$1 address=$2
    shift 2
    (cd "$work" && arm-none-eabi-ld -Ttext="$address" -e _start "$@" -o "arm$cpu.elf")
    arm-none-eabi-objcopy -O binary "$work/arm$cpu.elf" "$work/arm$cpu.bin"
    truncate -s %512 "$work/arm$cpu.bin"
}
link 9 0x02000000 crt9.o main9.o
link 7 0x037F8000 crt7.o main7.o thumb7.o
cartridge ARM7WRESTLER "$work" 0x02000000 0x037F8000 >"$out/arm7wrestler.nds"
echo "built arm7wrestler.nds"
