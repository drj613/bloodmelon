#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes a complete package from ../cpu, ../cpu-decoded and the files here.

    ./make.py OUTDIR [--plant NAME] [--gated]        line B, the tight decoded loop
    ./make.py OUTDIR --lean STEP,STEP [--gated]      line A, the fetch loop (lean.py)

With `--data` either line also takes ../cpu-paths' data path (translation cache, block
transfers, protection rebuild). `--inline-data` puts line B's RAM accesses in the loop.
Build with `BLOOD_CC=$PWD/jcc-clang` too, to keep branches inside 32-byte blocks.

Build OUTDIR with `BLOOD_QUERY_V2_COLD=1 blood build --release --lto thin`. OUTDIR is
replaced. `--plant` leaves one thing out on purpose, to show that a check catches it.
"""
import argparse
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CPU = os.path.join(HERE, "..", "cpu")
DEC = os.path.join(HERE, "..", "cpu-decoded")
PATHS = os.path.join(HERE, "..", "cpu-paths")
sys.dont_write_bytecode = True
sys.path.insert(0, CPU)
sys.path.insert(1, DEC)
sys.path.insert(2, HERE)

import importlib.util  # noqa: E402

import lean  # noqa: E402

from variants import VARIANTS, Tree, functions  # noqa: E402

_spec = importlib.util.spec_from_file_location("decmake", os.path.join(DEC, "make.py"))
dec = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(dec)

_spec = importlib.util.spec_from_file_location("pathsmake", os.path.join(PATHS, "variants.py"))
paths = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(paths)

# ../cpu-paths' best set: data path, block transfers, jumps, ARM7 cycle times, protection maps
DATA = ["tlb", "arena", "usertag", "inlineslow", "block", "jumpfast", "cyc7", "pudiff", "putimes"]


def decode_part():
    """The decoder of ../cpu-decoded: its exec.blood up to the handlers."""
    text = open(os.path.join(DEC, "exec.blood")).read()
    return text[:text.index("// ---- running ---")]


def loop_text(undo=()):
    """loop.blood with the loop written twice: without and with the trace."""
    text = open(os.path.join(HERE, "loop.blood")).read()
    a, b = functions(text)["run_entries"]
    body = text[a:b]
    plain = "\n".join(x for x in body.split("\n") if not x.strip().startswith("//T "))
    if "trace" in undo:   # one loop that tests the trace switch, not two
        plain = body.replace("//T if ", "if c.tr_on && ")
    traced = body.replace("//T ", "")
    out = (text[:a] + plain.replace("fn run_entries(", "fn run_plain(") + "\n"
           + traced.replace("fn run_entries(", "fn run_traced(") + text[b:])
    head, sep, tail = out.rpartition("//T @overflow(wrap)")
    out = head + (sep + tail).replace("//T ", "")
    for name in (u for u in undo if u != "trace"):
        for old, new in zip(UNDO[name][::2], UNDO[name][1::2]):
            assert old in out, name
            out = out.replace(old, new)
    return out


# Takes one idea of the tight loop back out, to measure what it is worth.
UNDO = {
    # R15 is stored by every entry
    "r15": ("        let stat: u32 = ST_DONE\n", "        c.r[15u64] = pc_at(base, i, sh)\n        let stat: u32 = ST_DONE\n"),
    # the timestamp is stored by every instruction
    "ts": ("            left -= n.to_u64().to_i64()\n", "            left -= n.to_u64().to_i64()\n            c.ts = c.target - left.to_u64()\n"),
    # an unconditional entry looks its condition up too
    "al": ("if (e & E_COND) == 0u64 || passes(c.cpsr, e) {", "if passes(c.cpsr, e) {"),
}


# name: (file, text, what replaces it). Each must make a check fail.
PLANTS = {
    # a load or store into decoded code does not invalidate
    # with --data: a page with decoded code may stay in the cache's write tables
    "warm_code": None,
    "no_mark": ("loop.blood", "fn marked(m: Mem, phys: u32) -> bool { m.cmap[((phys >> 5u32) & 0x3FFFFu32).to_u64()] != 0u8 }",
                "fn marked(m: Mem, phys: u32) -> bool { false }"),
}


def gated(tree):
    """Not a speed variant: `bench` stops itself (SIGSTOP) before and after the frame loop, so
    that a tracer counts only that (as in ../cpu-paths)."""
    tree.sub("perf.blood", "    fn read(", '    fn ctl(nr: i64, a: i64, b: i64) -> i64 = "syscall";\n    fn read(')
    tree.write("perf.blood", tree.read("perf.blood") + """
/// getpid, then kill(pid, SIGSTOP).
fn gate() needs { Perf } {
    let _ = Perf.ctl(62, Perf.ctl(39, 0i64, 0i64), 19i64)
}
""")
    tree.sub("main.blood", "    let i0: u64 = counter(instr)\n", "    gate()\n    let i0: u64 = counter(instr)\n")
    tree.sub("main.blood", "    let i1: u64 = counter(instr)\n", "    gate()\n    let i1: u64 = counter(instr)\n")


def tight(tree, plant, undo):
    knobs = argparse.Namespace(run_max=32, no_special=False, no_lean=False, no_link="link" in undo,
                               no_jc="jc" in undo, no_mid=False)
    # the reference patches, with our decoded.blood and exec.blood in place of the decoded one's
    real = shutil.copy

    def copy(src, dst):
        if os.path.basename(src) in ("decoded.blood", "exec.blood"):
            return None
        return real(src, dst)

    dec.shutil.copy = copy
    try:
        dec.decoded(tree, knobs)
    finally:
        dec.shutil.copy = real
    tree.write("tight.blood", open(os.path.join(HERE, "tight.blood")).read())
    tree.write("decode_ent.blood", decode_part())
    tree.write("loop.blood", loop_text([u for u in undo if u in UNDO or u == "trace"]))
    if "al" in undo:   # the entry that ends a run must then pass its own test
        tree.sub("tight.blood", "code.ent[code.used] = OP_END.to_u64()\n",
                 "code.ent[code.used] = OP_END.to_u64() | (14u64 << 26u32)\n")
    if plant in PLANTS and PLANTS[plant]:
        name, old, new = PLANTS[plant]
        tree.sub(name, old, new)


def jumpfast_b(tree):
    """`jumpfast` on line B: the two ARM7 fetch functions it calls come with ../cpu's
    `codeptr`, which line B does not otherwise apply."""
    fetch = paths.e1.FETCH
    fetch = fetch[fetch.index("@overflow(wrap)\n@inline\nfn fetch7_32("):]
    # `arena` has run: name the two memories the way it does
    fetch = fetch.replace("m.main", "m.ram[0u64..4194304u64]").replace("m.wram7", "m.ram[4194304u64..4259840u64]")
    tree.write("core.blood", tree.read("core.blood") + "\n" + fetch)
    paths.OURS["jumpfast"](tree)


def cyc7_b(tree):
    """`cyc7` on line B. The loop's linked jumps and the lean ARM7 jump do not go through the
    reference's jump, so they must refresh the cached ARM7 code times themselves."""

    class Shim(Tree):
        def sub(self, name, old, new, *count):
            if name == "vectors.blood":   # ../cpu-decoded already passes the code cache here
                old = old.replace("execute7(mut c7, mut m)", "execute7(mut c7, mut m, mut k.c7)")
                new = new.replace("execute7(mut c7, mut m)", "execute7(mut c7, mut m, mut k.c7)")
            return Tree.sub(self, name, old, new, *count)

    paths.OURS["cyc7"](Shim(tree.root))
    tree.sub("tight.blood", "pub fn lean_jump7(mut c: Cpu, m: Mem, target: u32) -> bool {",
             "pub fn lean_jump7(mut c: Cpu, mut m: Mem, target: u32) -> bool {")
    tree.sub("tight.blood", "    if !readable7(m, addr) { return false }\n",
             "    if !readable7(m, addr) { return false }\n    set_code7(mut m, c.code_cycles, thumb)\n")
    tree.sub("core.blood", "lean_jump7(mut c, m, addr)", "lean_jump7(mut c, mut m, addr)", 2)   # and jumpfast's plain copy
    tree.sub("loop.blood", "fn enter_run7(mut c: Cpu, m: Mem,", "fn enter_run7(mut c: Cpu, mut m: Mem,")
    tree.sub("loop.blood", "    let at: u64 = if thumb != 0u32 { 0u64 } else { 2u64 }\n",
             "    set_code7(mut m, index, thumb != 0u32)\n    let at: u64 = if thumb != 0u32 { 0u64 } else { 2u64 }\n")
    tree.sub("loop.blood", "enter_run7(mut c, m, addr, thumb)", "enter_run7(mut c, mut m, addr, thumb)")


def mark_test(tree):
    """The other way to invalidate with a cache: every page may be written directly, and each
    write through the cache tests the mark of its line. A marked one is treated as a miss."""
    marked = "m.cmap[(((m.{t}[s + 1u64] + (addr & 0xFFFu32)) >> 5u32) & 0x3FFFFu32).to_u64()] == 0u8"
    for t, k in (("tlb9w", "tlb_key9(c, addr)"), ("tlb7w", "tlb_key7(addr)")):
        tree.sub("tlb.blood", f"if m.{t}[s] == {k} {{", f"if m.{t}[s] == {k} && " + marked.format(t=t) + " {", 2)
        tree.sub("loop.blood", f"        if m.{t}[s] != {k} {{ return MISS }}\n" if t == "tlb9w" else f"    if m.{t}[s] != {k} {{ return MISS }}\n",
                 (f"        if m.{t}[s] != {k} || !(" if t == "tlb9w" else f"    if m.{t}[s] != {k} || !(")
                 + marked.format(t=t) + ") { return MISS }\n")
    # a block of up to 16 words lies in at most three lines
    tree.sub("block.blood", "    c.data_cycles = (((times >> 8u32)",
             "    if write {\n"
             "        let from: u32 = base + (first & 0xFFFu32)\n"
             "        for line in (from >> 5u32)..(((from + ((count - 1u32) << 2u32)) >> 5u32) + 1u32) {\n"
             "            if m.cmap[(line & 0x3FFFFu32).to_u64()] != 0u8 { return TLB_NONE }\n"
             "        }\n"
             "    }\n"
             "    c.data_cycles = (((times >> 8u32)")


def data_loop(tree, plant, test_marks):
    """Line B with ../cpu-paths' data path: the loop's accesses go through the cache, and a
    page with decoded code is kept out of the cache's write tables (or, with `--mark-test`,
    every write through the cache tests its line's mark)."""
    text = tree.read("loop.blood")
    a = text.index("@overflow(wrap)\n@inline(always)\nfn fast_load(")
    b = text.rindex("@inline", 0, text.index("fn ld32("))
    tree.write("loop.blood", text[:a] + open(os.path.join(HERE, "tlbfast.part")).read() + text[b:])
    # the places marks are numbered by are places in the RAM array
    tree.sub("tight.blood", "pub const PHYS_SWRAM: u32 = 0x40_0000\n", "pub const PHYS_SWRAM: u32 = 0x41_0000\n")
    tree.sub("tight.blood", "pub const PHYS_WRAM7: u32 = 0x40_8000\n", "pub const PHYS_WRAM7: u32 = 0x40_0000\n")
    if test_marks:
        if plant != "warm_code":
            mark_test(tree)
        return
    tree.write("codepage.blood", open(os.path.join(HERE, "codepage.part")).read())
    tree.sub("mem.blood", "    fail: u32 = 0,", "    codepage: [u8; 2048] = [0u8; 2048],\n    fail: u32 = 0,")
    tree.sub("tight.blood", "m.cmap[((phys >> 5u32) & 0x3FFFFu32).to_u64()] = 1u8 }",
             "m.cmap[((phys >> 5u32) & 0x3FFFFu32).to_u64()] = 1u8; note_code_page(mut m, phys) }")
    tree.sub("tight.blood", "    m.hits_code += 1u64\n", "    drop_code_page(mut m, phys)\n    m.hits_code += 1u64\n")
    if plant != "warm_code":
        for n in ("9", "7"):
            line = "    if base == TLB_NONE { return }\n"
            tail = ("    let times: u32 = 0x01_0101u32\n" if n == "9" else "    let at: u64 = (page >> 15u32)")
            tree.sub("tlb.blood", line + tail,
                     line + "    if write && m.codepage[(base >> 12u32).to_u64()] != 0u8 { return }\n" + tail)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out")
    p.add_argument("--plant", choices=sorted(PLANTS) + ["stale_dtcm", "stale_link7", "stale_pu", "stale_window", "stale_wram"])
    p.add_argument("--gated", action="store_true")
    p.add_argument("--mark-test", action="store_true", help="line B with --data: a mark test on each cached write")
    p.add_argument("--inline-data", action="store_true", help="line B: the RAM accesses inlined into the loop's arms")
    p.add_argument("--untraced", action="store_true", help="the `smc` command runs with the trace off")
    p.add_argument("--undo", help="line B: comma-separated ideas to take back out (UNDO, link, jc)")
    p.add_argument("--lean", help="comma-separated steps of lean.py, or `none`")
    p.add_argument("--data", action="store_true", help="with ../cpu-paths' data path")
    args = p.parse_args()
    out = os.path.abspath(args.out)
    assert out not in (HERE, os.path.abspath(CPU), os.path.abspath(DEC))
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
    for name in dec.BEFORE:
        VARIANTS[name](tree)
    if args.lean is None:
        undo = args.undo.split(",") if args.undo else []
        assert all(u in UNDO or u in ("trace", "link", "jc") for u in undo), undo
        tight(tree, args.plant, undo)
        if args.data:
            for name in DATA:
                {"jumpfast": jumpfast_b, "cyc7": cyc7_b}.get(name, paths.OURS[name])(tree)
            data_loop(tree, args.plant, args.mark_test)
        if args.inline_data:
            text = tree.read("loop.blood")
            for kind in ("ld", "st"):
                text = text.replace(f"@inline(never)\nfn {kind}", f"@inline(always)\nfn {kind}")
            tree.write("loop.blood", text)
    else:
        VARIANTS["codeptr"](tree)
        for step in args.lean.split(","):
            if step != "none":
                lean.STEPS[step](tree)
        if args.data:
            for name in DATA:
                paths.OURS[name](tree)
    if args.plant == "stale_link7":   # line B with --data: a linked ARM7 jump keeps the old code times
        assert args.data and args.lean is None
        tree.sub("loop.blood", "    set_code7(mut m, index, thumb != 0u32)\n", "")
        tree.sub("tight.blood", "    set_code7(mut m, c.code_cycles, thumb)\n", "")
    elif args.plant and args.plant.startswith("stale_") and args.plant != "stale_window":
        assert args.data, "the plants of ../cpu-paths need --data"
        paths.OURS[args.plant](tree)
    if args.plant == "stale_window":   # line A: a CP15 change does not rebuild the fetch window
        tree.sub("cp15.blood", "            set_window(mut c, m)\n", "", 2)
    dec.smc(tree, args.lean is not None)
    if args.untraced:   # `smc` runs the loop that is timed, not the traced copy
        tree.sub("smc.blood", "    c.tr_on = true\n", "    c.tr_on = false\n")
    for name in dec.AFTER:
        VARIANTS[name](tree)
    if args.gated:
        gated(tree)


if __name__ == "__main__":
    main()
