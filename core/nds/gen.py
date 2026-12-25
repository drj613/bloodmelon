#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the two generated source files.

    ./gen.py path/to/melonDS/src/ARM_InstrTable.h [--check]

The argument is the instruction table of melonDS 94f9bf5; its two tables are the decoder,
quirks included. `--check` compares with the files on disk and writes nothing.

  gen_forms.blood     one function for each handler and CPU. The CPU, and for data
                      processing and single loads and stores the form, are constants that
                      the compiler folds into the one body in alu.blood, loadstore.blood or
                      the file of the handler.
  gen_dispatch.blood  run_arm_9, run_arm_7, run_thumb_9, run_thumb_7
"""
import os
import re
import sys

HEAD = """// SPDX-License-Identifier: GPL-3.0-or-later
// Written by gen.py from melonDS's ARM_InstrTable.h. Do not edit.
// Copyright 2016-2026 melonDS team.

namespace nds;
"""

ALU_NAME = re.compile(r"A_(AND|EOR|SUB|RSB|ADD|ADC|SBC|RSC|ORR|MOV|BIC|MVN|TST|TEQ|CMP|CMN)_"
                      r"(IMM|REG_(LSL|LSR|ASR|ROR)_(IMM|REG))(_S)?")
SINGLE_NAME = re.compile(r"A_(LDR|STR|LDRB|STRB|LDRH|STRH|LDRSB|LDRSH|LDRD|STRD)(_POST)?_"
                         r"(IMM|REG(?:_(LSL|LSR|ASR|ROR))?)")
TESTS = {"TST", "TEQ", "CMP", "CMN"}
WORD = {"LDR", "STR", "LDRB", "STRB"}
SIGNATURE = "(mut c: Cpu, mut sys: Sys, mut ar: Arena)"
CPUS = (("9", "ARM9"), ("7", "ARM7"))


def body_call(name, cpu):
    """The call a handler's wrapper makes."""
    m = ALU_NAME.fullmatch(name)
    if m:
        op, operand, shift, by, s = m.groups()
        form = "Imm" if operand == "IMM" else shift.capitalize() + by.capitalize()
        flags = "true" if s or op in TESTS else "false"
        return f"alu({cpu}, Alu.{op.capitalize()}, Operand.{form}, {flags}, mut c, mut sys, mut ar)"
    m = SINGLE_NAME.fullmatch(name)
    if m:
        op, post, operand, shift = m.groups()
        if operand == "IMM":
            offset = "Imm12" if op in WORD else "Imm8"
        else:
            offset = shift.capitalize() + "Imm" if op in WORD else "Reg"
        return (f"single({cpu}, Transfer.{op.capitalize()}, Offset.{offset}, "
                f"{'true' if post else 'false'}, mut c, mut sys, mut ar)")
    return f"{name.lower()}({cpu}, mut c, mut sys, mut ar)"


def forms(names):
    out = []
    for name in names:
        for suffix, cpu in CPUS:
            out.append(f"\n@overflow(wrap)\npub fn {name.lower()}_{suffix}{SIGNATURE} {{\n"
                       f"    {body_call(name, cpu)}\n}}\n")
    return "".join(out)


def table(text, name, size):
    body = text[text.index(name + f"[{size}]"):]
    body = body[body.index("{") + 1:body.index("};")]
    body = re.sub(r"//.*", "", body)
    out = [x.strip().replace("_DBG", "") for x in body.split(",") if x.strip()]
    assert len(out) == size, (name, len(out))
    return out


def wrapped(words, indent):
    """`words` joined with `|`, in lines of at most 100 columns."""
    lines = [indent + words[0]]
    for word in words[1:]:
        if len(lines[-1]) + len(word) + 3 > 98:
            lines.append(indent + word)
        else:
            lines[-1] += " | " + word
    return " |\n".join(lines)


def dispatch(fn, names, suffix):
    """A `match` with one arm for each handler, listing every index that runs it. The
    handler of the last index is the `_` arm."""
    last = names[-1]
    indices = {}
    for i, name in enumerate(names):
        if name != last:
            indices.setdefault(name, []).append(f"{i}u32")
    out = [f"\n@inline(always)\npub fn {fn}_{suffix}(index: u32, mut c: Cpu, mut sys: Sys, mut ar: Arena) {{",
           f"    match index & {len(names) - 1}u32 {{"]
    for name, words in indices.items():
        arm, call = wrapped(words, " " * 8), f"{name.lower()}_{suffix}(mut c, mut sys, mut ar),"
        one = f"{arm} => {call}"
        out.append(one if "\n" not in one and len(one) <= 100 else f"{arm} =>\n            {call}")
    out.append(f"        _ => {last.lower()}_{suffix}(mut c, mut sys, mut ar),")
    out += ["    }", "}", ""]
    return "\n".join(out)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    args = [a for a in sys.argv[1:] if a != "--check"]
    if len(args) != 1:
        sys.exit("usage: gen.py path/to/ARM_InstrTable.h [--check]")
    with open(args[0]) as f:
        text = f.read()
    arm = table(text, "ARMInstrTable", 4096)
    thumb = table(text, "THUMBInstrTable", 1024)
    # BLX with an immediate has no table entry: the ARM9's loop calls it on condition 0xF
    names = sorted(set(arm)) + sorted(set(thumb))
    files = {
        "gen_forms.blood": HEAD + forms(names) + "\n@overflow(wrap)\npub fn a_blx_imm_9" + SIGNATURE
        + " {\n    a_blx_imm(ARM9, mut c, mut sys, mut ar)\n}\n",
        "gen_dispatch.blood": HEAD + "".join(
            dispatch(fn, t, suffix) for fn, t in (("run_arm", arm), ("run_thumb", thumb)) for suffix, _ in CPUS),
    }
    stale = []
    for name, body in files.items():
        path = os.path.join(here, name)
        if "--check" in sys.argv:
            if not os.path.exists(path):
                stale.append(name)
            else:
                with open(path) as f:
                    if f.read() != body:
                        stale.append(name)
        else:
            with open(path, "w") as f:
                f.write(body)
    if stale:
        sys.exit("not what gen.py writes: " + " ".join(stale) + "; run gen.py without --check")


if __name__ == "__main__":
    main()
