#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plants one error at a time in the cartridge slot and requires the vectors to catch each."""

import argparse
import re
import sys
from pathlib import Path

sys.dont_write_bytecode = True

from run import build, case_directories, run

# (what, file, text, the wrong text)
ERRORS = [
    ("KEY1 table read four bytes late", "cart_key1.blood",
     "const KEY1_IN_BIOS7: u64 = 0x30", "const KEY1_IN_BIOS7: u64 = 0x34"),
    ("KEY2 state loaded one bit off", "cart_slot.blood",
     "key2_seed1.reverse_bits() >> 25u64", "key2_seed1.reverse_bits() >> 24u64"),
    ("block gap every 1024 bytes, not 512", "cart_slot.blood",
     "let delay: u32 = 4u32 + (if (pos & 0x1FFu32) == 0u32",
     "let delay: u32 = 4u32 + (if (pos & 0x3FFu32) == 0u32"),
    ("block end IRQ enabled by the wrong bit", "cart_slot.blood",
     "spi_cnt & (1u16 << 14u16)", "spi_cnt & (1u16 << 13u16)"),
    ("ARM7 DMA started with the ARM9 mode", "cart_slot.blood",
     "if cpu == 0u32 { 0x05u32 } else { 0x12u32 }", "if cpu == 0u32 { 0x05u32 } else { 0x05u32 }"),
    ("save reads wrap at half the memory", "cart_save.blood",
     "ar.b[SRAM + (address & sys.guest.cart.sram_length.wrapping_sub(1u32)).to_u64()]",
     "ar.b[SRAM + (address & (sys.guest.cart.sram_length.wrapping_sub(1u32) >> 1u32)).to_u64()]"),
    ("write enable latch kept after a write", "cart_save.blood",
     "    sys.guest.cart.sram_status &= ~STATUS_WRITE_ENABLED\n    sys.guest.cart.sram_save_addr = 0u32",
     "    sys.guest.cart.sram_save_addr = 0u32"),
    ("slot reachable by the CPU that does not own it", "cart_slot.blood",
     "sys.guest.cart.cart_active && sys.guest.cart.cpu_select.to_u32() == cpu",
     "sys.guest.cart.cart_active"),
    ("game code bytes read as unsigned", "cart_rom.blood",
     "code |= 0xFFFF_FF00u32 << at", "code |= 0u32 << at"),
    ("cartridge in reset takes commands", "cart_protocol.blood",
     "    if sys.guest.cart.reset_state { return }\n", ""),
    ("cartridge in reset answers", "cart_protocol.blood",
     "    if sys.guest.cart.reset_state { return 0u32 }\n", ""),
    ("byte write below bit 13 keeps the save chip selected", "cart_slot.blood",
     "if (old & ~val & (1u32 << 13u32)) != 0u32 {", "if (old & ~val & mask & (1u32 << 13u32)) != 0u32 {"),
    ("ARM7 program end added in 32 bits", "cart_rom.blood",
     "arm7.to_u64() + arm7_len.to_u64() > padded", "arm7.wrapping_add(arm7_len).to_u64() > padded"),
    ("R4 card known by its title alone", "cart_rom.blood",
     "code == 0x414D_5341u32 && r4_title(rom)", "r4_title(rom)"),
    ("empty slot left active by a loaded state", "cart_slot.blood",
     "    if sys.guest.cart.cart_type == CART_NONE { sys.guest.cart.cart_active = false }\n", ""),
    ("refused ROM forgets the secure area", "cart_rom.blood",
     "    let padded: u64 = 0x1000u64\n", "    sys.host.cart.secure_at = 0u32\n    let padded: u64 = 0x1000u64\n"),
    ("homebrew ROM below 0x8000 redirected", "cart_protocol.blood",
     "at < 0x8000u32 && sys.guest.cart.cart_type != CART_HOMEBREW", "at < 0x8000u32"),
    ("sector read not restarted by its command", "cart_protocol.blood",
     "(code == 0xC0u8 || code == 0xC1u8)", "code == 0xC1u8"),
    ("sector buffer kept by a new cartridge", "cart_rom.blood",
     "    sys.guest.cart.sector = [0u32; 128]\n", ""),
    ("sector buffer cleared by a reset", "cart_protocol.blood",
     "    sys.guest.cart.spi_selected = false\n    cart_save_reset(mut sys)",
     "    sys.guest.cart.spi_selected = false\n    sys.guest.cart.sector = [0u32; 128]\n    cart_save_reset(mut sys)"),
]


def plant(number: int, work: Path, vectors: Path) -> bool:
    """Builds the slot with one error and says whether the vectors catch it."""
    what, name, old, new = ERRORS[number]
    checker = build(work, (name, old, new))
    for arguments in (["case", *case_directories(vectors)], ["insert", str(vectors / "insert")]):
        result = run(checker, arguments, capture_output=True, text=True)
        # a trap counts as caught only if a counted difference precedes it
        found = re.search(r"^.*: .*, [1-9][0-9]* differences$", result.stdout, re.MULTILINE)
        if result.returncode == 1 and found:
            print(f"caught  {what}: {found.group(0).split('/')[-1]}", flush=True)
            return True
    print(f"MISSED  {what}", flush=True)
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True, help="scratch directory for the builds")
    parser.add_argument("vectors", type=Path, help="the directory cartvec wrote")
    args = parser.parse_args()
    caught = [plant(n, args.work.resolve(), args.vectors.resolve()) for n in range(len(ERRORS))]
    print(f"{sum(caught)} of {len(ERRORS)} planted errors caught")
    return 0 if all(caught) else 1


if __name__ == "__main__":
    sys.exit(main())
