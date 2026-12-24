#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the generated handlers and the decode tables.

    ./gen.py path/to/ARM_InstrTable.h [--check]

The argument is melonDS's instruction table (94f9bf5); the two tables in it are the
decoder, quirks included. `--check` only compares with the files on disk.
  arm_alu.blood   the data-processing instructions, one function per operand form
  arm_mem.blood   single loads and stores, one function per addressing form
  decode.blood    `run_arm` and `run_thumb`
"""
import os
import re
import sys

HEAD = """// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from melonDS ({src}). Copyright 2016-2026 melonDS team.
// Written by gen.py; change that and run it again.

/// {doc}
namespace cpu;
"""

# ---- data processing -------------------------------------------------------

LOGICAL = {"AND", "EOR", "ORR", "MOV", "BIC", "MVN", "TST", "TEQ"}
TESTS = {"TST", "TEQ", "CMP", "CMN"}
OPS = ["AND", "EOR", "SUB", "RSB", "ADD", "ADC", "SBC", "RSC", "ORR", "MOV", "BIC", "MVN",
       "TST", "TEQ", "CMP", "CMN"]
SHIFTS = ["LSL", "LSR", "ASR", "ROR"]


def operand2(form, shifter_sets_c):
    """Lines that bind `b`."""
    if form == "IMM":
        out = ["let b: u32 = (c.cur & 0xFFu32).rotate_right((c.cur >> 7u32) & 0x1Eu32)"]
        if shifter_sets_c:
            out.append("if ((c.cur >> 7u32) & 0x1Eu32) != 0u32 { set_c(mut c, (b >> 31u32) != 0u32) }")
        return out
    _, shift, by = form.split("_")
    fn = shift.lower()
    if by == "IMM":
        out = ["let x: u32 = c.r[(c.cur & 15u32).to_u64()]",
               "let s: u32 = (c.cur >> 7u32) & 31u32"]
        if shifter_sets_c:
            out.append(f"let b: u32 = {fn}_imm_s(mut c, x, s)")
        elif shift == "ROR":
            out.append("let b: u32 = ror_imm(c.cpsr, x, s)")
        else:
            out.append(f"let b: u32 = {fn}_imm(x, s)")
        return out
    out = ["let x: u32 = reg_late(c, c.cur & 15u32)",
           "let s: u32 = c.r[((c.cur >> 8u32) & 15u32).to_u64()] & 0xFFu32"]
    out.append(f"let b: u32 = {fn}_reg_s(mut c, x, s)" if shifter_sets_c else f"let b: u32 = {fn}_reg(x, s)")
    return out


def operation(op, sets_flags):
    """Lines that bind `res`, and set the flags when the instruction does."""
    out = []
    if op not in ("MOV", "MVN"):
        out.append("let a: u32 = c.r[((c.cur >> 16u32) & 15u32).to_u64()]")
    logical = {"AND": "a & b", "TST": "a & b", "EOR": "a ^ b", "TEQ": "a ^ b", "ORR": "a | b",
               "BIC": "a & ~b", "MOV": "b", "MVN": "~b"}
    if op in logical:
        out.append(f"let res: u32 = {logical[op]}")
        if sets_flags:
            out.append("set_nz(mut c, (res >> 31u32) != 0u32, res == 0u32)")
        return out
    plain = {"SUB": "a - b", "CMP": "a - b", "RSB": "b - a", "ADD": "a + b", "CMN": "a + b",
             "ADC": "a + b + ((c.cpsr >> 29u32) & 1u32)",
             "SBC": "a - b - (1u32 - ((c.cpsr >> 29u32) & 1u32))",
             "RSC": "b - a - (1u32 - ((c.cpsr >> 29u32) & 1u32))"}
    if not sets_flags:
        out.append(f"let res: u32 = {plain[op]}")
        return out
    flags = "set_nzcv(mut c, (res >> 31u32) != 0u32, res == 0u32, "
    if op in ("SUB", "CMP"):
        out += ["let res: u32 = a - b", flags + "carry_sub(a, b), ovf_sub(a, b))"]
    elif op == "RSB":
        out += ["let res: u32 = b - a", flags + "carry_sub(b, a), ovf_sub(b, a))"]
    elif op in ("ADD", "CMN"):
        out += ["let res: u32 = a + b", flags + "carry_add(a, b), ovf_add(a, b))"]
    elif op == "ADC":
        out += ["let tmp: u32 = a + b", "let carry: u32 = (c.cpsr >> 29u32) & 1u32", "let res: u32 = tmp + carry",
                flags + "carry_add(a, b) || carry_add(tmp, carry), ovf_adc(a, b, carry))"]
    else:
        x, y = ("a", "b") if op == "SBC" else ("b", "a")
        out += [f"let tmp: u32 = {x} - {y}", "let carry: u32 = 1u32 - ((c.cpsr >> 29u32) & 1u32)",
                "let res: u32 = tmp - carry",
                flags + f"carry_sub({x}, {y}) && carry_sub(tmp, carry), ovf_sbc({x}, {y}, carry))"]
    return out


def alu(name):
    m = re.fullmatch(r"A_(\w\w\w)_(IMM|REG_(?:LSL|LSR|ASR|ROR)_(?:IMM|REG))(_S)?(_DBG)?", name)
    op, form, s = m.group(1), m.group(2), bool(m.group(3))
    test = op in TESTS
    sets_flags = test or s
    shifter_sets_c = sets_flags and op in LOGICAL
    by_reg = form.startswith("REG_") and form.endswith("_REG")
    body = operand2(form, shifter_sets_c) + operation(op, sets_flags)
    body.append("add_ci(mut c, m, 1i32)" if by_reg else "add_c(mut c, m)")
    if not test:
        if s:
            body.append("write_rd_s(mut c, mut m, res)")
        else:
            body.append("write_rd(mut c, mut m, res)")
    return func(name, body)


def func(name, body):
    lines = "".join(f"    {x}\n" for x in body)
    return f"\n@overflow(wrap)\npub fn {name.lower()}(mut c: Cpu, mut m: Mem) {{\n{lines}}}\n"


ALU_HELPERS = """
/// Rm of a shift by register: PC reads one word further on.
@overflow(wrap)
fn reg_late(c: Cpu, i: u32) -> u32 {
    let v: u32 = c.r[(i & 15u32).to_u64()]
    if i == 15u32 { v + 4u32 } else { v }
}

/// Rd of an instruction without the S bit: writing PC jumps, without interworking.
fn write_rd(mut c: Cpu, mut m: Mem, res: u32) {
    let rd: u32 = (c.cur >> 12u32) & 15u32
    if rd == 15u32 {
        jump_to(mut c, mut m, res & ~1u32, false)
    } else {
        c.r[rd.to_u64()] = res
    }
}

/// Rd with the S bit: writing PC also restores CPSR.
fn write_rd_s(mut c: Cpu, mut m: Mem, res: u32) {
    let rd: u32 = (c.cur >> 12u32) & 15u32
    if rd == 15u32 {
        jump_to(mut c, mut m, res, true)
    } else {
        c.r[rd.to_u64()] = res
    }
}
"""

# ---- loads and stores -----------------------------------------------------

RN = "c.r[((c.cur >> 16u32) & 15u32).to_u64()]"
RD = "c.r[((c.cur >> 12u32) & 15u32).to_u64()]"
RD_I = "(c.cur >> 12u32) & 15u32"
SET_RN = "c.r[((c.cur >> 16u32) & 15u32).to_u64()] = "


def word_offset(form):
    """Lines that bind `off` for LDR, STR, LDRB, STRB."""
    if form == "IMM":
        out = ["let raw: u32 = c.cur & 0xFFFu32"]
    else:
        shift = form.split("_")[1]
        out = ["let x: u32 = c.r[(c.cur & 15u32).to_u64()]", "let s: u32 = (c.cur >> 7u32) & 31u32"]
        out.append("let raw: u32 = ror_imm(c.cpsr, x, s)" if shift == "ROR" else f"let raw: u32 = {shift.lower()}_imm(x, s)")
    out.append("let off: u32 = if (c.cur & 0x80_0000u32) != 0u32 { raw } else { 0u32 - raw }")
    return out


def half_offset(form):
    if form == "IMM":
        out = ["let raw: u32 = (c.cur & 0xFu32) | ((c.cur >> 4u32) & 0xF0u32)"]
    else:
        out = ["let raw: u32 = c.r[(c.cur & 15u32).to_u64()]"]
    out.append("let off: u32 = if (c.cur & 0x80_0000u32) != 0u32 { raw } else { 0u32 - raw }")
    return out


def stored_word():
    """STR reads PC one word further on; the other stores do not."""
    return [f"let rd: u32 = {RD_I}", "let held: u32 = c.r[rd.to_u64()]",
            "let v: u32 = if rd == 15u32 { held + 4u32 } else { held }"]


def writeback_pre():
    return ["if (c.cur & 0x20_0000u32) != 0u32 {", f"    {SET_RN}addr", "}"]


def access(op, post):
    """The body after the offset."""
    b = []
    if op in ("LDRD", "STRD"):
        b.append("if c.num != 0u32 { return }")
    if post:
        b.append(f"let addr: u32 = {RN}")
    else:
        b.append(f"let addr: u32 = {RN} + off")

    post_wb = [f"let base: u32 = {RN} + off", f"{SET_RN}base"]

    if op in ("STR", "STRB", "STRH"):
        if op == "STR":
            b += stored_word()
        else:
            b.append(f"let v: u32 = {RD}")
        width = {"STR": 32, "STRB": 8, "STRH": 16}[op]
        b.append(f"write{width}(mut c, mut m, addr, v)")
        b += post_wb if post else writeback_pre()
        b.append("add_cd(mut c, m)")
    elif op == "LDR":
        b.append("let got: u64 = read32(mut c, mut m, addr)")
        b += post_wb if post else writeback_pre()
        b += ["add_cdi(mut c, m)", "ldr_result(mut c, mut m, got, addr)"]
    elif op == "LDRB":
        b.append("let got: u64 = read8(mut c, mut m, addr)")
        b += post_wb if post else writeback_pre()
        b += ["add_cdi(mut c, m)", f"set_reg(mut c, {RD_I}, got)"]
    elif op in ("LDRH", "LDRSB", "LDRSH"):
        # these write the base back before the access
        b += post_wb if post else writeback_pre()
        width = 8 if op == "LDRSB" else 16
        b.append(f"let got: u64 = read{width}(mut c, mut m, addr)")
        b.append(f"set_reg(mut c, {RD_I}, got)")
        if op != "LDRH":
            b.append(f"sext{width}(mut c, (({RD_I})).to_u64())")
        b.append("add_cdi(mut c, m)")
    else:
        # LDRD and STRD: an odd Rd is rounded down
        b += post_wb if post else writeback_pre()
        b.append(f"let r: u32 = ({RD_I}) & 14u32")
        if op == "LDRD":
            b += ["let first: u64 = read32(mut c, mut m, addr)", "set_reg(mut c, r, first)",
                  "let second: u32 = read32s(mut c, mut m, addr + 4u32)", "c.r[(r + 1u32).to_u64()] = second",
                  "add_cdi(mut c, m)"]
        else:
            b += ["let first: u32 = c.r[r.to_u64()]", "write32(mut c, mut m, addr, first)",
                  "let second: u32 = c.r[(r + 1u32).to_u64()]", "write32s(mut c, mut m, addr + 4u32, second)",
                  "add_cd(mut c, m)"]
    return b


def mem(name):
    m = re.fullmatch(r"A_(LDR|STR|LDRB|STRB|LDRH|STRH|LDRSB|LDRSH|LDRD|STRD)(_POST)?_(IMM|REG(?:_(?:LSL|LSR|ASR|ROR))?)", name)
    op, post, form = m.group(1), bool(m.group(2)), m.group(3)
    offset = word_offset(form) if op in ("LDR", "STR", "LDRB", "STRB") else half_offset(form)
    return func(name, offset + access(op, post))


MEM_HELPERS = """
/// Writes what `LDR` read: rotated by the low address bits, and a jump for PC.
fn ldr_result(mut c: Cpu, mut m: Mem, got: u64, addr: u32) {
    if got >= ABORTED { return }
    let v: u32 = got.to_u32().rotate_right((addr & 3u32) << 3u32)
    let rd: u32 = (c.cur >> 12u32) & 15u32
    if rd == 15u32 {
        jump_to(mut c, mut m, if c.num == 1u32 { v & ~1u32 } else { v }, false)
    } else {
        c.r[rd.to_u64()] = v
    }
}
"""

# ---- the tables ---------------------------------------------------------------


def table(text, name, size):
    body = text[text.index(name + f"[{size}]"):]
    body = body[body.index("{") + 1:body.index("};")]
    body = re.sub(r"//.*", "", body)
    out = [x.strip() for x in body.split(",") if x.strip()]
    assert len(out) == size, (name, len(out))
    return out


def dispatch(fn, names, mask):
    lines = [f"\npub fn {fn}(icode: u32, mut c: Cpu, mut m: Mem) {{", f"    match icode & {mask}u32 {{"]
    for i, n in enumerate(names[:-1]):
        lines.append(f"        {i}u32 => {handler(n)}(mut c, mut m),")
    lines.append(f"        _ => {handler(names[-1])}(mut c, mut m),")
    lines += ["    }", "}", ""]
    return "\n".join(lines)


def handler(name):
    return name.replace("_DBG", "").lower()


def is_alu(n):
    return re.fullmatch(r"A_(%s)_(IMM(_S)?|REG_\w+)" % "|".join(OPS), n) is not None


def is_mem(n):
    return re.match(r"A_(LDR|STR)(B|H|SB|SH|D)?_", n) is not None


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    args = [a for a in sys.argv[1:] if a != "--check"]
    text = open(args[0]).read()
    arm = table(text, "ARMInstrTable", 4096)
    thumb = table(text, "THUMBInstrTable", 1024)
    names = sorted({n.replace("_DBG", "") for n in arm})
    files = {
        "arm_alu.blood": HEAD.format(src="ARMInterpreter_ALU.cpp", doc="Data processing: every operation with every second operand.")
        + ALU_HELPERS + "".join(alu(n) for n in names if is_alu(n)),
        "arm_mem.blood": HEAD.format(src="ARMInterpreter_LoadStore.cpp", doc="Single loads and stores.")
        + MEM_HELPERS + "".join(mem(n) for n in names if is_mem(n)),
        "decode.blood": HEAD.format(src="ARM_InstrTable.h", doc="ARM instructions are chosen by bits 27-20 and 7-4, Thumb ones by bits 15-6.")
        + dispatch("run_arm", arm, 4095) + dispatch("run_thumb", thumb, 1023),
    }
    stale = []
    for name, body in files.items():
        path = os.path.join(here, name)
        if "--check" in sys.argv:
            if not os.path.exists(path) or open(path).read() != body:
                stale.append(name)
        else:
            open(path, "w").write(body)
    if stale:
        sys.exit("stale: " + " ".join(stale))


if __name__ == "__main__":
    main()
