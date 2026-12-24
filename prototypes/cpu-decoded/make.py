#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes a complete package: the reference interpreter with the decoded one in place of
its run loops.

    ./make.py OUTDIR [--ref] [--run-max N] [--no-special] [--no-lean] [--no-link] [--no-jc] [--no-mid]

`--ref` leaves the reference's loops alone (its fastest exact variant), with the same
extra commands, to compare against. The other switches take one step of the design out:
    --run-max 1     one entry per lookup: decoding saved, but no straight runs
    --no-special    every entry runs the reference handler on its word
    --no-lean       a jump always fetches the two words, as the reference does
    --no-link       every jump leaves the run loop and is looked up again
    --no-jc         no table of recent jumps: every lookup walks the block tables
    --no-mid        a run is found only by its first address
Build OUTDIR with `blood build --release --lto thin`. OUTDIR is replaced.
"""
import argparse
import os
import re
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CPU = os.path.join(HERE, "..", "cpu")
sys.path.insert(0, CPU)
sys.dont_write_bytecode = True

from variants import VARIANTS, Tree, functions  # noqa: E402
from gen_forms import forms_text  # noqa: E402

BEFORE = ["inline", "arrays", "slicecheck", "views"]
AFTER = ["percpu", "always"]


def drop_function(tree, name, fn):
    """Removes a function and the comment lines above it."""
    text = tree.read(name)
    a, b = functions(text)[fn]
    lines = text[:a].split("\n")
    while lines and (lines[-1].startswith("///") or lines[-1] == ""):
        lines.pop()
    tree.write(name, "\n".join(lines) + "\n\n" + text[b:])


def patch_body(tree, name, fn, old, new, count=1):
    """`sub` within one function."""
    text = tree.read(name)
    a, b = functions(text)[fn]
    body = text[a:b]
    found = body.count(old)
    assert found == count, f"{name}: fn {fn}: {found} of {old!r}, wanted {count}"
    tree.write(name, text[:a] + body.replace(old, new) + text[b:])


def mark(phys):
    return rf"mark_check(mut c, mut m, {phys})"


def stores(tree):
    """A mark test before every store into memory that code can run from."""
    main = "store(mut m.main, (addr & 0x3F_FFFFu32 & al).to_u64(), size, val)"
    for fn in ("bus9_write", "bus7_write"):
        patch_body(tree, "bus.blood", fn, main, mark("addr & 0x3F_FFFFu32") + "\n        " + main)
        patch_body(tree, "bus.blood", fn, "store(mut m.swram, at, size, val)",
                   mark("PHYS_SWRAM + at.to_u32()") + "\n            store(mut m.swram, at, size, val)")
    wram = "store(mut m.wram7, (addr & 0xFFFFu32 & al).to_u64(), size, val)"
    patch_body(tree, "bus.blood", "bus7_write", wram, mark("PHYS_WRAM7 + (addr & 0xFFFFu32)") + "\n            " + wram)
    for size, fn in (("size", "data_write"), ("4u32", "write32s")):
        itcm = f"store(mut m.itcm, (addr & 0x7FFFu32).to_u64(), {size}, val)"
        patch_body(tree, "bus.blood", fn, itcm, mark("PHYS_ITCM + (addr & 0x7FFFu32)") + "\n            " + itcm)
    for ram, base, count in (("main", "", 1), ("swram", "PHYS_SWRAM + ", 2), ("wram7", "PHYS_WRAM7 + ", 1)):
        old = f"store(mut m.{ram}, at, size, val)"
        patch_body(tree, "bus.blood", "ram_write", old, mark(f"{base}at.to_u32()") + "\n                " + old, count)


def jumps(tree, lean):
    tree.sub("core.blood", "    if c.num == 0u32 { jump9(mut c, mut m, addr, restore) } else { jump7(mut c, mut m, addr, restore) }\n",
             "    c.jumped = true\n"
             "    if c.num == 0u32 { jump9(mut c, mut m, addr, restore) } else { jump7(mut c, mut m, addr, restore) }\n"
             "    refresh_cyc(mut c, m)\n"
             "    c.pc0 = c.r[15u64]\n")
    for fn, call, at in (
            ("jump9", "lean_jump9(mut c, mut m, addr, newregion != oldregion)",
             "    c.region_code_cycles = m.mt9[(addr >> 12u32).to_u64() * 4u64].to_u32().to_i32()\n"),
            ("jump7", "lean_jump7(mut c, m, addr)", "    c.code_cycles = (addr >> 15u32).to_i32()\n")):
        first = f"    if c.lazy && {call} {{ return }}\n" if lean else ""
        # the plain jump fetches the words itself; runs go on only if they can be re-read
        patch_body(tree, "core.blood", fn, at, at + first + "    let was: bool = c.lazy\n    c.lazy = false\n")
    keep = "    if was && !c.kicked && readable(c, m, addr) { c.lazy = true }\n"
    check = "    if (pu_bits(c, m, addr) & 4u8) == 0u8 { prefetch_abort(mut c, mut m) }\n"
    patch_body(tree, "core.blood", "jump9", check, keep + check)
    text = tree.read("core.blood")
    a, b = functions(text)["jump7"]
    assert text[a:b].endswith("\n}\n")
    tree.write("core.blood", text[:b - 2] + keep + text[b - 2:])


def smc(tree, ref):
    """The `smc` command (smc.blood), in both builds, to compare them on small programs."""
    shutil.copy(os.path.join(HERE, "smc.blood"), tree.root)
    if ref:
        tree.sub("smc.blood", "    let k: Codes = Codes {}\n", "")
    else:
        tree.sub("smc.blood", "execute9(mut c9, mut m)", "execute9(mut c9, mut m, mut k.c9)")
        tree.sub("smc.blood", "execute7(mut c7, mut m)", "execute7(mut c7, mut m, mut k.c7)")
        # to stderr, which smc.py shows but does not compare
        tree.sub("smc.blood", "    out.push_str(\"ram\")\n",
                 "    std.sys.Stdio.eprintln(\"run=${c9.count + c7.count} stepped=${c9.stepped + c7.stepped} "
                 "invalidated=${m.hits_code} runs=${k.c9.builds + k.c7.builds}\")\n    out.push_str(\"ram\")\n")
    tree.sub("main.blood", 'args.len() == 2u64 && args[0u64] == "vectors"',
             'args.len() == 2u64 && (args[0u64] == "vectors" || args[0u64] == "smc")')
    tree.sub("main.blood", "if vectors { run_vectors(args[1u64])? }",
             'if args[0u64] == "smc" { run_smc(args[1u64])? } else if vectors { run_vectors(args[1u64])? }')


def decoded(tree, args):
    for name in ("decoded.blood", "exec.blood"):
        shutil.copy(os.path.join(HERE, name), tree.root)
    tree.write("forms.blood", forms_text(os.path.join(CPU, "decode.blood")))
    tree.write("knobs.blood", "// SPDX-License-Identifier: GPL-3.0-or-later\n\n/// The switches make.py sets.\n"
               "namespace cpu;\n\n"
               f"pub const RUN_MAX: u64 = {args.run_max}\n"
               f"pub const SPECIAL: bool = {'false' if args.no_special else 'true'}\n"
               f"pub const LINK_RUNS: bool = {'false' if args.no_link or args.no_lean else 'true'}\n"
               f"pub const JUMP_CACHE: bool = {'false' if args.no_jc else 'true'}\n"
               f"pub const MID_ENTRY: bool = {'false' if args.no_mid else 'true'}\n")
    for fn in ("execute9", "execute7"):
        drop_function(tree, "core.blood", fn)
    tree.sub("core.blood", "    kicked: bool = false,\n",
             "    kicked: bool = false,\n"
             "    lazy: bool = false,        // next0 and next1 are not kept: memory has them\n"
             "    jumped: bool = false,      // the running instruction went elsewhere\n"
             "    one: bool = false,         // stop after one instruction, decoded afresh\n"
             "    cyc: [u32; 4] = [0u32; 4], // fetch cost by entry class\n"
             "    stepped: u64 = 0,          // instructions run fetch by fetch\n"
             "    hint: u64 = 0,             // where a linked jump goes on\n"
             "    pc0: u32 = 0,              // R15 as the running reference handler or its jump left it\n"
             "    in_generic: bool = false,  // inside a reference handler\n"
             "    jc: [u64; 2048] = [0u64; 2048], // recent jumps: key, first entry\n")
    jumps(tree, not args.no_lean)

    tree.sub("mem.blood", "    fail: u32 = 0,\n",
             "    cmap: [u8; 262144] = [0u8; 262144],   // 32-byte lines that hold decoded code\n"
             "    pgen: [u32; 8192] = [0u32; 8192],     // per 1 KiB: bumped when its code changes\n"
             "    flushes: u64 = 0,\n    hits_code: u64 = 0,\n"
             "    cepoch: u64 = 4294967296u64,          // bumped on every invalidation\n    fail: u32 = 0,\n")

    stores(tree)
    tree.sub("bus.blood", "9u32 => m.biosprot = (val & 0xFFFFu64).to_u32(),",
             "9u32 => { settle(mut c, m); m.biosprot = (val & 0xFFFFu64).to_u32(); code_flush(mut m) },")
    tree.sub("bus.blood", "5u32 => map_swram(mut m, (val & 0xFFu64).to_u32()),",
             "5u32 => { settle(mut c, m); map_swram(mut m, (val & 0xFFu64).to_u32()); code_flush(mut m) },")
    tree.sub("bus.blood", "        _ => diverge(mut c, mut m, FAIL_FIELD, field.to_u64(), 0u64),\n    }\n",
             "        _ => diverge(mut c, mut m, FAIL_FIELD, field.to_u64(), 0u64),\n    }\n"
             "    if field >= 6u32 && field <= 8u32 { refresh_cyc(mut c, m) }\n")

    for old in ("        0x100u32 => {\n", "        0x911u32 => {\n"):
        tree.sub("cp15.blood", old, old + "            let size: u32 = m.itcm_size\n            settle(mut c, m)\n")
    tree.sub("cp15.blood", "            c.exc_base = if (val & 0x2000u32) != 0u32 { 0xFFFF_0000u32 } else { 0u32 }\n",
             "            c.exc_base = if (val & 0x2000u32) != 0u32 { 0xFFFF_0000u32 } else { 0u32 }\n"
             "            if m.itcm_size != size { code_flush(mut m) }\n")
    tree.sub("cp15.blood", "            update_itcm(mut m)\n        },\n",
             "            update_itcm(mut m)\n            if m.itcm_size != size { code_flush(mut m) }\n        },\n")

    tree.sub("state.blood", "    c7.data_cycles = 0i32\n    true\n",
             "    c7.data_cycles = 0i32\n    code_flush(mut m)\n    true\n")

    # the caches go where the CPUs go
    tree.sub("replay.blood", "fn run_turn(mut c: Cpu, mut m: Mem) {", "fn run_turn(mut c: Cpu, mut m: Mem, mut code: Code) {")
    tree.sub("replay.blood", "execute9(mut c, mut m) } else { execute7(mut c, mut m) }",
             "execute9(mut c, mut m, mut code) } else { execute7(mut c, mut m, mut code) }")
    tree.sub("replay.blood", "mut m: Mem, frame: u64) -> bool {", "mut m: Mem, mut k: Codes, frame: u64) -> bool {")
    tree.sub("replay.blood", "run_turn(mut c9, mut m)", "run_turn(mut c9, mut m, mut k.c9)")
    tree.sub("replay.blood", "run_turn(mut c7, mut m)", "run_turn(mut c7, mut m, mut k.c7)")
    tree.sub("main.blood", "    let c7: Cpu = Cpu {}\n", "    let c7: Cpu = Cpu {}\n    let k: Codes = Codes {}\n", 2)
    tree.sub("main.blood", "run_frame(mut c9, mut c7, mut m, frame)", "run_frame(mut c9, mut c7, mut m, mut k, frame)")
    tree.sub("main.blood", "run_frame(mut c9, mut c7, mut m, first + done)", "run_frame(mut c9, mut c7, mut m, mut k, first + done)")
    tree.sub("main.blood", "    let sum: u64 = scan(m)\n",
             "    std.sys.Stdio.eprintln(\"decoded: runs9=${k.c9.builds} entries9=${k.c9.built} runs7=${k.c7.builds} entries7=${k.c7.built} "
             "clears=${k.c9.clears + k.c7.clears} blocks9=${k.c9.blocks} blocks7=${k.c7.blocks} used9=${k.c9.used} used7=${k.c7.used} flushes=${m.flushes} invalidated=${m.hits_code} stepped9=${c9.stepped} stepped7=${c7.stepped}\")\n"
             "    let sum: u64 = scan(m)\n")

    tree.sub("vectors.blood", "mut c9: Cpu, mut c7: Cpu, mut m: Mem) -> Result {",
             "mut c9: Cpu, mut c7: Cpu, mut m: Mem, mut k: Codes) -> Result {")
    tree.sub("vectors.blood", "        c9.cycles = BIAS\n", "        c9.one = true\n        c9.cycles = 0i32\n")
    tree.sub("vectors.blood", "        c7.cycles = BIAS\n", "        c7.one = true\n        c7.cycles = 0i32\n")
    tree.sub("vectors.blood", "        execute9(mut c9, mut m)\n", "        execute9(mut c9, mut m, mut k.c9)\n")
    tree.sub("vectors.blood", "        execute7(mut c7, mut m)\n", "        execute7(mut c7, mut m, mut k.c7)\n")
    for c in ("c9", "c7"):
        tree.sub("vectors.blood",
                 f"res.cycles = if {c}.halted != 0u32 {{ ({c}.cycles - BIAS).to_i64().to_u64().to_u32() }}\n"
                 f"            else {{ ({c}.ts - BIAS.to_i64().to_u64()).to_u32() }}\n",
                 f"res.cycles = if {c}.halted != 0u32 {{ {c}.cycles.to_i64().to_u64().to_u32() }}\n"
                 f"            else {{ {c}.ts.to_u32() }}\n")
    tree.sub("vectors.blood", "const BIAS: i32 = 100000\n", "")
    tree.sub("vectors.blood", "profile_at, mut c9, mut c7, mut m)", "profile_at, mut c9, mut c7, mut m, mut k)", 2)
    text = tree.read("vectors.blood")
    text, n = re.subn(r"(?<!fn )check_block\(([^()]*)\)", r"check_block(\1, mut k)", text)
    assert n == 2, n
    tree.write("vectors.blood", text)
    tree.sub("vectors.blood", "mut groups: Vec<Group>, mut passed: u64) {", "mut groups: Vec<Group>, mut passed: u64, mut k: Codes) {")
    tree.sub("vectors.blood", "    let c7: Cpu = Cpu {}\n", "    let c7: Cpu = Cpu {}\n    let k: Codes = Codes {}\n")
    tree.sub("vectors.blood", "    update_pu_regions(mut m, true)\n}", "    update_pu_regions(mut m, true)\n    code_flush(mut m)\n}")
    tree.sub("vectors.blood", "    out.push_str(\"vectors=$count",
             "    let decoded: u64 = c9.count + c7.count - c9.stepped - c7.stepped\n"
             "    out.push_str(\"decoded=$decoded stepped=${c9.stepped + c7.stepped}\\n\")\n"
             "    out.push_str(\"vectors=$count")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out")
    p.add_argument("--ref", action="store_true")
    p.add_argument("--run-max", type=int, default=32)
    p.add_argument("--no-special", action="store_true")
    p.add_argument("--no-lean", action="store_true")
    p.add_argument("--no-link", action="store_true")
    p.add_argument("--no-jc", action="store_true")
    p.add_argument("--no-mid", action="store_true")
    args = p.parse_args()
    out = os.path.abspath(args.out)
    assert out not in (HERE, os.path.abspath(CPU))
    assert 1 <= args.run_max <= 38
    if os.path.exists(out):
        assert os.path.exists(os.path.join(out, ".variant")), f"{out} exists and is not a generated copy"
        shutil.rmtree(out)
    os.makedirs(out)
    for f in os.listdir(CPU):
        if f.endswith(".blood") and os.path.isfile(os.path.join(CPU, f)):
            shutil.copy(os.path.join(CPU, f), out)
    with open(os.path.join(out, ".variant"), "w") as f:
        f.write(" ".join(sys.argv[2:]) + "\n")
    tree = Tree(out)
    for name in BEFORE:
        VARIANTS[name](tree)
    if args.ref:
        VARIANTS["codeptr"](tree)
    else:
        decoded(tree, args)
    smc(tree, args.ref)
    for name in AFTER:
        VARIANTS[name](tree)


if __name__ == "__main__":
    main()
