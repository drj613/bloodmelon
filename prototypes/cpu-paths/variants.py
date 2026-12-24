#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes a copy of ../cpu's best exact build with changes to data access, flags, jumps and
cycle sums applied, to measure one against another.

    ./variants.py OUTDIR [NAME...]

With no NAME the copy is ../cpu's `inline arrays slicecheck views codeptr percpu always`.
Each NAME is one change on top (ours below, or one of ../cpu's). OUTDIR is replaced. Build
the copy as usual. A change that no longer matches the source is an error.
"""
import importlib.util
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True   # nothing is written beside ../cpu
spec = importlib.util.spec_from_file_location("e1", os.path.join(HERE, "..", "cpu", "variants.py"))
e1 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(e1)

BEFORE = ["inline", "arrays", "slicecheck", "views", "codeptr"]
AFTER = ["percpu", "always"]


def part(name):
    with open(os.path.join(HERE, name)) as f:
        return f.read()


def main_ram(tree):
    """How this copy names main RAM."""
    return "m.ram[0u64..4194304u64]" if "    ram: [u8;" in tree.read("mem.blood") else "m.main"


def pieces(name):
    """The `//--- where` and `//--- access` sections of a part."""
    text = part(name)
    where, access = text.split("//--- where\n")[1].split("//--- access\n")
    return where, access


def add_part(tree, source, name, **values):
    text = part(source)
    for k, v in values.items():
        text = text.replace("{" + k + "}", str(v))
    tree.write(name, text)


# ---- data access through a translation cache --------------------------------

SLOW = [
    ("@overflow(wrap)\n@inline\nfn data_read(mut c: Cpu",
     "@overflow(wrap)\n@cold\nfn data_read_slow(mut c: Cpu"),
    ("/// `DataRead32S`: the following word of a block transfer.\n@overflow(wrap)\npub fn read32s(",
     "/// `DataRead32S`: the following word of a block transfer.\n@overflow(wrap)\n@cold\nfn read32s_slow("),
    ("@overflow(wrap)\n@inline\nfn data_write(mut c: Cpu",
     "@overflow(wrap)\n@cold\nfn data_write_slow(mut c: Cpu"),
    ("@overflow(wrap)\npub fn write32s(", "@overflow(wrap)\n@cold\nfn write32s_slow("),
]


def cache(tree, entries):
    """`entries` slots in each of the four tables."""
    for old, new in SLOW:
        tree.sub("bus.blood", old, new)
    where, access = pieces("tlb-split.part")
    add_part(tree, "tlb.part", "tlb.blood", ENTRIES=entries, MASK=f"{(entries - 1) * 4:#x}u32",
             WHERE=where, ACCESS=access)
    words = entries * 4
    tables = "".join(f"    {t}: [u32; {words}] = [0u32; {words}],\n" for t in ("tlb9r", "tlb9w", "tlb7r", "tlb7w"))
    tree.sub("mem.blood", "    fail: u32 = 0,", tables + "    fail: u32 = 0,")
    # everything that changes where an address leads, who may use it, or what it costs
    for head in (
        "pub fn set_arm7_region(mut m: Mem, start: u64, end: u64, width16: bool, nonseq: u32, seq: u32) {\n",
        "pub fn update_region_timings(mut m: Mem, start: u64, end: u64) {\n",
        "pub fn update_dtcm(mut m: Mem) {\n",
        "pub fn update_itcm(mut m: Mem) {\n",
        "    if val == m.wramcnt { return }\n",
    ):
        tree.sub("mem.blood", head, head + "    tlb_flush(mut m)\n")
    add_test(tree)


def add_test(tree):
    add_part(tree, "tlbtest.part", "tlbtest.blood")
    tree.sub("main.blood", '        let vectors: bool = args.len() == 2u64 && args[0u64] == "vectors"\n',
             """        if args.len() == 3u64 && args[0u64] == "tlbtest" {
            return tlbtest(std.num.parse_u64(args[1u64]) ?? 1u64, std.num.parse_u64(args[2u64]) ?? 0u64)
        }
        let vectors: bool = args.len() == 2u64 && args[0u64] == "vectors"
""")


def tlb(tree):
    """One lookup per data access: host place, time and permission from a 256-entry table."""
    cache(tree, 256)


def tlb64(tree):
    """`tlb` with 64 entries a table."""
    cache(tree, 64)


def tlb1k(tree):
    """`tlb` with 1024 entries a table."""
    cache(tree, 1024)


def tlbstats(tree):
    """Not a speed variant: `bench` prints how often a fill ran and how often it filled."""
    tree.sub("mem.blood", "    fail: u32 = 0,", "    fills: [u64; 8] = [0u64; 8],\n    fail: u32 = 0,")
    for n, k in (("9", 0), ("7", 4)):
        head = f"pub fn tlb_fill{n}(" + ("c: Cpu, " if n == "9" else "") + "mut m: Mem, addr: u32, write: bool) {\n"
        tree.sub("tlb.blood", head, head + f"    m.fills[{k}u64 + (if write {{ 1u64 }} else {{ 0u64 }})] += 1u64\n")
    tree.sub("tlb.blood", "    let s: u64 = tlb_slot(page)\n    if write {\n        m.tlb9w",
             "    let s: u64 = tlb_slot(page)\n    m.fills[2u64 + (if write { 1u64 } else { 0u64 })] += 1u64\n    if write {\n        m.tlb9w")
    tree.sub("tlb.blood", "    let s: u64 = tlb_slot(page)\n    if write {\n        m.tlb7w",
             "    let s: u64 = tlb_slot(page)\n    m.fills[6u64 + (if write { 1u64 } else { 0u64 })] += 1u64\n    if write {\n        m.tlb7w")
    tree.sub("main.blood", "    let sum: u64 = scan(m)", """    std.sys.Stdio.eprintln("fills9 r=${m.fills[0u64]} w=${m.fills[1u64]} filled r=${m.fills[2u64]} w=${m.fills[3u64]}; fills7 r=${m.fills[4u64]} w=${m.fills[5u64]} filled r=${m.fills[6u64]} w=${m.fills[7u64]}")
    let sum: u64 = scan(m)""")


def gated(tree):
    """Not a speed variant: `bench` stops itself (SIGSTOP) before and after the frame loop, so
    that a tracer counts only that."""
    tree.sub("perf.blood", '    fn read(', '    fn ctl(nr: i64, a: i64, b: i64) -> i64 = "syscall";\n    fn read(')
    tree.write("perf.blood", tree.read("perf.blood") + """
/// getpid, then kill(pid, SIGSTOP).
fn gate() needs { Perf } {
    let _ = Perf.ctl(62, Perf.ctl(39, 0i64, 0i64), 19i64)
}
""")
    tree.sub("main.blood", "    let i0: u64 = counter(instr)\n", "    gate()\n    let i0: u64 = counter(instr)\n")
    tree.sub("main.blood", "    let i1: u64 = counter(instr)\n", "    gate()\n    let i1: u64 = counter(instr)\n")


# ---- one array for all plain memory -----------------------------------------

# each memory starts at a multiple of its size, so a place is `start | offset`
ARENA = (("main", 4194304), ("wram7", 65536), ("swram", 32768), ("itcm", 32768), ("dtcm", 16384))


def arena(tree):
    """After a cache: the main RAM, WRAMs and TCMs are one array, and a hit indexes it."""
    old_where, old_access = pieces("tlb-split.part")
    new_where, new_access = pieces("tlb-arena.part")
    tree.sub("tlb.blood", old_where, new_where)
    tree.sub("tlb.blood", old_access, new_access)
    at, places = 0, {}
    for name, size in ARENA:
        places[name] = f"m.ram[{at}u64..{at + size}u64]"
        at += size
    fields = tree.read("mem.blood")
    for name, size in ARENA:
        line = f"    {name}: [u8; {size}] = [0u8; {size}],\n"
        assert line in fields, name
        fields = fields.replace(line, f"    ram: [u8; {at}] = [0u8; {at}],\n" if name == "main" else "")
    tree.write("mem.blood", fields)
    for f in tree.files():
        text = tree.read(f)
        for name, size in ARENA:
            whole = rf"m\.{name}\[0u64\.\.(?:{size}u64|{size:#x}u64|0x{size >> 16:x}_{size & 0xffff:04x}u64|0x{size:04X}u64|0x40_0000u64|0x1_0000u64)\]"
            text = re.sub(whole, places[name], text)
            text = re.sub(rf"\bm\.{name}\b(?!\[0u64\.\.)", places[name], text)
        tree.write(f, text)


def usertag(tree):
    """After a cache: the mode's bit of a key is a field set when the mode changes."""
    tree.sub("core.blood", "    user_map: bool = false,", "    user_map: bool = false,\n    tag: u32 = 1,")
    tree.sub("core.blood", "        c.user_map = (newmode & 0x1Fu32) == 0x10u32\n",
             "        c.user_map = (newmode & 0x1Fu32) == 0x10u32\n        c.tag = if c.user_map { 3u32 } else { 1u32 }\n")
    for name in ("state.blood", "vectors.blood"):
        line = "c9.user_map = (c9.cpsr & 0x1Fu32) == 0x10u32\n"
        tree.sub(name, line, line.rstrip("\n") + "\n    c9.tag = if c9.user_map { 3u32 } else { 1u32 }\n")
    tree.sub("tlbtest.blood", "    c.user_map = user\n", "    c.user_map = user\n    c.tag = if user { 3u32 } else { 1u32 }\n")
    tree.sub("tlb.blood", "(if c.user_map { 3u32 } else { 1u32 })", "c.tag")


def inlineslow(tree):
    """After a cache: the original path is inlined into the miss, one call in place of two."""
    tree.sub("bus.blood", "@cold\nfn data_read_slow", "@inline\nfn data_read_slow")
    tree.sub("bus.blood", "@cold\nfn data_write_slow", "@inline\nfn data_write_slow")


def lazy(tree):
    """After `tlb`: a slot for every page in place of 256, filled on first use and dropped all
    at once by a generation number in the key."""
    for name in ("tlb.blood", "tlbtest.blood"):
        text = tree.read(name)
        text = text.replace("tlb_key9(c, ", "tlb_key9(m, c, ").replace("tlb_key7(addr)", "tlb_key7(m)")
        text = text.replace("tlb_key7(page)", "tlb_key7(m)")
        text = text.replace("fn tlb_key9(m, c, addr: u32)", "fn tlb_key9(m: Mem, c: Cpu, addr: u32)")
        text = text.replace("fn tlb_key9(c: Cpu, addr: u32)", "fn tlb_key9(m: Mem, c: Cpu, addr: u32)")
        text = text.replace("fn tlb_key7(addr: u32) -> u32 { (addr & 0xFFFF_F000u32) | 1u32 }",
                            "fn tlb_key7(m: Mem) -> u32 { m.gen | 1u32 }")
        text = text.replace("fn tlb_key7(m) -> u32 { (addr & 0xFFFF_F000u32) | 1u32 }",
                            "fn tlb_key7(m: Mem) -> u32 { m.gen | 1u32 }")
        tree.write(name, text)
    text = tree.read("tlb.blood")
    text = text.replace("(addr & 0xFFFF_F000u32) | (if c.user_map { 3u32 } else { 1u32 })",
                        "m.gen | (if c.user_map { 3u32 } else { 1u32 })")
    text = text.replace("(addr & 0xFFFF_F000u32) | c.tag", "m.gen | c.tag")
    text = text.replace("((addr >> 10u32) & TLB_MASK).to_u64()", "((addr >> 10u32) & 0x3F_FFFCu32).to_u64()")
    a, b = e1.functions(text)["tlb_flush"]
    text = text[:a] + "pub fn tlb_flush(mut m: Mem) {\n    m.gen = m.gen.wrapping_add(4u32)\n}\n" + text[b:]
    tree.write("tlb.blood", text)
    fields = tree.read("mem.blood")
    fields, n = re.subn(r"(tlb\w+): \[u32; \d+\] = \[0u32; \d+\],", r"\1: Vec<u32> = zeros32(0x40_0000u64),", fields)
    assert n == 4
    fields = fields.replace("    fail: u32 = 0,", "    gen: u32 = 0,\n    fail: u32 = 0,")
    fields = fields.replace("fn zeros(n: u64)", """fn zeros32(n: u64) -> Vec<u32> {
    let v: Vec<u32> = Vec.new()
    for _ in 0u64..n { v.push(0u32) }
    v
}

fn zeros(n: u64)""")
    tree.write("mem.blood", fields)


# ---- block transfers --------------------------------------------------------

BLOCK = {"arm_other.blood": ["a_ldm", "a_stm"], "thumb.blood": ["t_push", "t_pop", "t_stmia", "t_ldmia"]}


def block(tree):
    """After `arena`: LDM, STM, PUSH and POP check their whole range once."""
    for name, fns in BLOCK.items():
        for fn in fns:
            tree.sub(name, f"@overflow(wrap)\npub fn {fn}(mut c: Cpu", f"@overflow(wrap)\n@cold\nfn {fn}_slow(mut c: Cpu")
    add_part(tree, "block.part", "block.blood")
    add_part(tree, "blocktest.part", "blocktest.blood")
    tree.sub("tlbtest.blood", "changes, all agree\")\n    0u8\n", "changes, all agree\")\n    blocktest(seed, mut c9, mut m, count / 5u64)\n")


# ---- flags kept apart from CPSR ---------------------------------------------

def rewrite_flags(tree, kind):
    text = part("flags.part")
    body = text.split("//--- eager\n")[1].split("//--- lazy\n")[0]
    if kind == "lazy":
        body = text.split("//--- lazy\n")[1].split("//--- common\n")[0]
    head = text.split("//--- eager\n")[0]
    tree.write("flags.blood", head + body + text.split("//--- common\n")[1])

    core = tree.read("core.blood")
    for name in ("check_cond", "set_c", "set_nz", "set_nzcv"):
        a, b = e1.functions(core)[name]
        core = core[:a] + core[b:]
    tree.write("core.blood", core)
    fields = "    nz: u64 = 1,\n    cf: u32 = 0,\n    vf: u32 = 0,\n"
    if kind == "lazy":
        fields += "    cv_a: u32 = 0,\n    cv_b: u32 = 0,\n    kind: u32 = 0,\n"
    tree.sub("core.blood", "    cpsr: u32 = 0xD3,\n", "    cpsr: u32 = 0xD3,\n" + fields)

    # writers
    counts = {"add": 0, "sub": 0, "other": 0}
    for f in tree.files():
        if f == "flags.blood":
            continue
        text = tree.read(f)
        text = text.replace("set_nz(mut c, (res >> 31u32) != 0u32, res == 0u32)", "set_r(mut c, res)")

        def nzcv(m):
            rest = m.group(1).strip()
            for op, pattern in (("add", r"carry_add\((\w+), (\w+)\), ovf_add\(\1, \2\)\)"),
                                ("sub", r"carry_sub\((\w+), (\w+)\), ovf_sub\(\1, \2\)\)")):
                hit = re.fullmatch(pattern, rest)
                if hit:
                    counts[op] += 1
                    return f"set_r(mut c, res)\n{m.group(0)[:len(m.group(0)) - len(m.group(0).lstrip())]}set_cv_{op}(mut c, {hit.group(1)}, {hit.group(2)})"
            counts["other"] += 1
            return f"set_r(mut c, res)\n    set_cv(mut c, {rest}"

        text = re.sub(r"set_nzcv\(mut c, \(res >> 31u32\) != 0u32, res == 0u32,\s+([^\n]*)", nzcv, text)
        # readers of the carry
        text = text.replace("(c.cpsr >> 29u32) & 1u32", "flag_c(c)")
        text = text.replace("ror_imm(c.cpsr, ", "ror_imm(flag_c(c), ")
        text = text.replace("check_cond(c.cpsr, ", "check_cond(c, ")
        assert "set_nzcv(" not in text, f
        tree.write(f, text)
    assert (counts["add"], counts["sub"], counts["other"]) == (19, 28, 29), counts
    tree.sub("shift.blood", "pub fn ror_imm(cpsr: u32, x: u32, s: u32) -> u32 {", "pub fn ror_imm(cf: u32, x: u32, s: u32) -> u32 {")
    tree.sub("shift.blood", "((cpsr & FLAG_C) << 2u32)", "(cf << 31u32)")
    tree.sub("shift.blood", "((c.cpsr & FLAG_C) << 2u32)", "(flag_c(c) << 31u32)")
    # readers and writers of the whole register
    tree.sub("core.blood", "    let old: u32 = c.cpsr\n", "    let old: u32 = full_psr(c)\n", 6)
    tree.sub("core.blood", "    let mode: u32 = c.cpsr & 0x1Fu32\n    match mode {\n        0x11u32 => c.cpsr",
             "    let mode: u32 = c.cpsr & 0x1Fu32\n    c.cpsr = old\n    match mode {\n        0x11u32 => c.cpsr")
    tree.sub("core.blood", "    c.cpsr |= 0x10u32\n    update_mode(", "    load_psr(mut c, c.cpsr | 0x10u32)\n    update_mode(")
    tree.sub("arm_other.blood", "        _ => c.cpsr,\n", "        _ => full_psr(c),\n")
    tree.sub("arm_other.blood", "        _ => c.cpsr = v,\n", "        _ => load_psr(mut c, v),\n")
    tree.sub("arm_other.blood", "} else { c.cpsr }\n", "} else { full_psr(c) }\n")
    tree.sub("hash.blood", "pair(c.cpsr, ", "pair(full_psr(c), ")
    tree.sub("main.blood", "c.cpsr)", "full_psr(c))", 2)
    tree.sub("vectors.blood", "c.cpsr = word(d, s + 64u64)", "load_psr(mut c, word(d, s + 64u64))")
    tree.sub("vectors.blood", "if c.cpsr != word(", "if full_psr(c) != word(")
    tree.sub("state.blood", "c.cpsr = get32(d, at + 72u64) | 0x10u32", "load_psr(mut c, get32(d, at + 72u64) | 0x10u32)")


def flags(tree):
    """N and Z kept as the last result, C and V apart: nothing is merged into CPSR."""
    rewrite_flags(tree, "eager")


def flagscv(tree):
    """`flags`, and C and V of additions and subtractions worked out from the operands."""
    rewrite_flags(tree, "lazy")


def condfirst(tree):
    """After `flags`: EQ and NE look at Z alone, without building the four bits."""
    tree.sub("flags.blood", "    if cond == 14u32 { return true }\n",
             "    if cond == 14u32 { return true }\n    if cond < 2u32 { return (c.nz.to_u32() == 0u32) != (cond == 1u32) }\n")


# ---- jumps ------------------------------------------------------------------

REFILL_ARM = """        if c.code_kind == 1u32 && addr >= m.itcm_size {
            // both words from main RAM, the same two costs `code_read32_9` would give
            let cc: i32 = c.region_code_cycles
            let first: i32 = if cc == 0xFFi32 { 3i32 } else { cc }
            let second: i32 = if cc != 0xFFi32 { cc } else if ((addr + 4u32) & 0x1Fu32) == 0u32 { 3i32 } else { 1i32 }
            c.next0 = std.bytes.load_u32_le(m.main, (addr & 0x3F_FFFCu32).to_u64())
            c.next1 = std.bytes.load_u32_le(m.main, ((addr + 4u32) & 0x3F_FFFCu32).to_u64())
            c.code_cycles = second
            c.cycles += first + second
        } else {
"""

REFILL_THUMB = """        if c.code_kind == 1u32 && (addr & ~3u32) >= m.itcm_size {
            let cc: i32 = c.region_code_cycles
            let first: i32 = if cc == 0xFFi32 { 3i32 } else { cc }
            if (addr & 2u32) != 0u32 {
                let second: i32 = if cc != 0xFFi32 { cc } else if ((addr + 2u32) & 0x1Fu32) == 0u32 { 3i32 } else { 1i32 }
                c.next0 = std.bytes.load_u32_le(m.main, ((addr - 2u32) & 0x3F_FFFCu32).to_u64()) >> 16u32
                c.next1 = std.bytes.load_u32_le(m.main, ((addr + 2u32) & 0x3F_FFFCu32).to_u64())
                c.code_cycles = second
                c.cycles += first + second
            } else {
                let a: u32 = std.bytes.load_u32_le(m.main, (addr & 0x3F_FFFCu32).to_u64())
                c.next0 = a
                c.next1 = a >> 16u32
                c.code_cycles = first
                c.cycles += first
            }
        } else if (addr & 2u32) != 0u32 {
"""

CHECK_ONCE = """    let key: u32 = (addr & 0xFFFF_F000u32) | c.tag
    if key != m.exec_ok {
        if (pu_bits(c, m, addr) & 4u8) == 0u8 { prefetch_abort(mut c, mut m) } else { m.exec_ok = key }
    }
}"""


def jumpfast(tree):
    """After `tlb` and `usertag`: a refill from main RAM tests once for both words, the ARM7's
    jumps fetch as its sequential fetch does, and a code page's permission is checked once."""
    core = tree.read("core.blood")
    spans = e1.functions(core)
    plain = ""
    for name in ("jump9", "jump7"):
        a, b = spans[name]
        plain += "\n" + core[a:b].replace(f"fn {name}(", f"fn {name}_plain(")
    a, b = spans["jump9"]
    body = core[a:b]

    def sub(old, new, count=1):
        nonlocal body
        assert body.count(old) == count, (old, body.count(old))
        body = body.replace(old, new)

    ram = main_ram(tree)
    refill_arm, refill_thumb = (s.replace("load_u32_le(m.main, ", f"load_u32_le({ram}, ") for s in (REFILL_ARM, REFILL_THUMB))
    sub("""        if (addr & 2u32) != 0u32 {
            let a: u32 = code_read32_9(mut c, mut m, addr - 2u32, true)""",
        refill_thumb + """            let a: u32 = code_read32_9(mut c, mut m, addr - 2u32, true)""")
    sub("""        let a: u32 = code_read32_9(mut c, mut m, addr, true)
        c.next0 = a
        c.cycles += c.code_cycles
        let b: u32 = code_read32_9(mut c, mut m, addr + 4u32, false)
        c.next1 = b
        c.cycles += c.code_cycles
""", refill_arm + """            let a: u32 = code_read32_9(mut c, mut m, addr, true)
            c.next0 = a
            c.cycles += c.code_cycles
            let b: u32 = code_read32_9(mut c, mut m, addr + 4u32, false)
            c.next1 = b
            c.cycles += c.code_cycles
        }
""")
    sub("    if (pu_bits(c, m, addr) & 4u8) == 0u8 { prefetch_abort(mut c, mut m) }\n}", CHECK_ONCE)
    core = core[:a] + body + core[b:]
    a, b = e1.functions(core)["jump7"]
    body = core[a:b]
    sub("bus7_read16(mut c, mut m, ", "fetch7_16(mut c, mut m, ", 2)
    sub("bus7_read32(mut c, mut m, ", "fetch7_32(mut c, mut m, ", 2)
    core = core[:a] + body + core[b:] + plain
    tree.write("core.blood", core)
    tree.sub("mem.blood", "    fail: u32 = 0,", "    exec_ok: u32 = 0,\n    fail: u32 = 0,")
    a, b = e1.functions(tree.read("tlb.blood"))["tlb_flush"]
    text = tree.read("tlb.blood")
    tree.write("tlb.blood", text[:a] + text[a:b].replace("pub fn tlb_flush(mut m: Mem) {\n", "pub fn tlb_flush(mut m: Mem) {\n    m.exec_ok = 0u32\n") + text[b:])
    add_part(tree, "jumptest.part", "jumptest.blood")
    # after the other tests, on the same memories: two sets of them do not fit a stack frame
    call = "jumptest(seed, mut c9, mut m, count / 2u64)\n"
    text = tree.read("tlbtest.blood")
    if "    blocktest(seed, mut c9, mut m, count / 5u64)\n" in text:
        text = text.replace("    blocktest(seed, mut c9, mut m, count / 5u64)\n",
                            "    let r: u8 = blocktest(seed, mut c9, mut m, count / 5u64)\n    if r != 0u8 { return r }\n    " + call)
    else:
        assert "changes, all agree\")\n    0u8\n" in text
        text = text.replace("changes, all agree\")\n    0u8\n", "changes, all agree\")\n    " + call)
    tree.write("tlbtest.blood", text)


def cyc9(tree):
    """ARM9: `code_cycles` holds what a sum adds, so a sum is one load. The one case that
    differed (THUMB, the opcode from the second half of the last word) is zeroed by the jump."""
    core = tree.read("core.blood")
    a, b = e1.functions(core)["jump9"]
    body = core[a:b]
    assert body.count("        c.cpsr |= FLAG_T\n") == 1
    body = body.replace("        c.cpsr |= FLAG_T\n",
                        "        if (c.r[15u64] & 2u32) != 0u32 { c.code_cycles = 0i32 }\n        c.cpsr |= FLAG_T\n")
    core = core[:a] + body + core[b:]
    old = "if (c.r[15u64] & 2u32) != 0u32 { 0i32 } else { c.code_cycles }"
    assert core.count(old) == 4
    tree.write("core.blood", core.replace(old, "c.code_cycles"))
    # the recorded states keep the unzeroed value: compare what a sum would add
    tree.sub("vectors.blood", "if c.code_cycles != word(d, s + 160u64).to_i32() ||",
             "if c.code_cycles != (if c.num == 0u32 && (c.r[15u64] & 2u32) != 0u32 && (c.cpsr & FLAG_T) != 0u32 "
             "{ 0i32 } else { word(d, s + 160u64).to_i32() }) ||")


SET_CODE7 = """
/// The ARM7's code times in the region and state it is executing in.
@overflow(wrap)
pub fn set_code7(mut m: Mem, index: i32, thumb: bool) {
    m.code7_index = index
    m.code7_thumb = thumb
    let at: u64 = index.to_u64() * 4u64 + (if thumb { 0u64 } else { 2u64 })
    m.code7_n = m.t7[at].to_u32().to_i32()
    m.code7_s = m.t7[at + 1u64].to_u32().to_i32()
}
"""


def cyc7(tree):
    """ARM7: the two code times a sum needs are looked up by the jump, not by every sum."""
    tree.sub("mem.blood", "    fail: u32 = 0,",
             "    code7_n: i32 = 0,\n    code7_s: i32 = 0,\n    code7_index: i32 = 0,\n"
             "    code7_thumb: bool = false,\n    fail: u32 = 0,")
    text = tree.read("mem.blood")
    a, b = e1.functions(text)["set_arm7_region"]
    body = text[a:b].rstrip()
    assert body.endswith("}")
    body = body[:-1] + "    set_code7(mut m, m.code7_index, m.code7_thumb)\n}\n"
    tree.write("mem.blood", text[:a] + body + text[b:] + SET_CODE7)
    core = tree.read("core.blood")
    a, b = e1.functions(core)["jump7"]
    body = core[a:b]
    for flag, thumb in (("|=", "true"), ("&= ~", "false")):
        if flag == "|=": old = "        c.cpsr |= FLAG_T\n"
        else: old = "        c.cpsr &= ~FLAG_T\n"
        assert body.count(old) == 1
        body = body.replace(old, "        set_code7(mut m, c.code_cycles, %s)\n" % thumb + old)
    core = core[:a] + body + core[b:]
    for old, new, n in (
            ("t7(c, m, c.code_cycles, if (c.cpsr & FLAG_T) != 0u32 { 1u64 } else { 3u64 })", "m.code7_s", 1),
            ("t7(c, m, c.code_cycles, if (c.cpsr & FLAG_T) != 0u32 { 0u64 } else { 2u64 })", "m.code7_n", 3)):
        assert core.count(old) == n, (old, core.count(old))
        core = core.replace(old, new)
    tree.write("core.blood", core)
    tree.sub("state.blood", "    c7.code_cycles = (c7.r[15u64] >> 15u32).to_i32()\n",
             "    c7.code_cycles = (c7.r[15u64] >> 15u32).to_i32()\n"
             "    set_code7(mut m, c7.code_cycles, (c7.cpsr & FLAG_T) != 0u32)\n")
    tree.sub("vectors.blood", "        execute7(mut c7, mut m)\n",
             "        set_code7(mut m, c7.code_cycles, (c7.cpsr & FLAG_T) != 0u32)\n        execute7(mut c7, mut m)\n")
    if "tlbtest.blood" in tree.files():
        # no check runs ARM7 code across a timing change: state the invariant after every change
        tree.sub("tlbtest.blood", "    for i in 0u64..count {\n        let r: u32 = draw(mut s)\n",
                 "    set_code7(mut m, 0x400i32, false)\n    for i in 0u64..count {\n        let r: u32 = draw(mut s)\n")
        tree.sub("tlbtest.blood", "            changes += 1u64\n",
                 "            changes += 1u64\n"
                 "            let at: u64 = m.code7_index.to_u64() * 4u64 + 2u64\n"
                 "            if m.code7_n != m.t7[at].to_u32().to_i32() || m.code7_s != m.t7[at + 1u64].to_u32().to_i32() {\n"
                 "                std.sys.Stdio.eprintln(\"tlbtest: seed $seed: the ARM7's cached code times are stale at access $i\")\n"
                 "                return 1u8\n"
                 "            }\n")


# Each leaves out one thing that keeps the cache honest. `tlbtest` must fail on every one.

def stale_dtcm(tree):
    tree.sub("mem.blood", "pub fn update_dtcm(mut m: Mem) {\n    tlb_flush(mut m)\n",
             "pub fn update_dtcm(mut m: Mem) {\n")


def stale_wram(tree):
    tree.sub("mem.blood", "    if val == m.wramcnt { return }\n    tlb_flush(mut m)\n",
             "    if val == m.wramcnt { return }\n")


def stale_pu(tree):
    tree.sub("mem.blood", "end: u64) {\n    tlb_flush(mut m)\n    let pu_priv_",
             "end: u64) {\n    let pu_priv_")


def stale_time7(tree):
    tree.sub("mem.blood", "seq: u32) {\n    tlb_flush(mut m)\n", "seq: u32) {\n")


def stale_mode(tree):
    """A cache without `usertag`: the mode is left out of the key."""
    tree.sub("tlb.blood", "(if c.user_map { 3u32 } else { 1u32 })", "1u32")


def pudiff(tree):
    """A region change rewrites only the pages whose protection value differs."""
    for name in ("update_pu_region", "update_pu_regions"):
        text = tree.read("mem.blood")
        a, b = e1.functions(text)[name]
        above = text[:a].split("\n")
        while above[-2].startswith("///"):   # its documentation goes with it
            del above[-2]
        tree.write("mem.blood", "\n".join(above) + text[b:])
    tree.sub("mem.blood", "    fail: u32 = 0,", "    runs: Runs = Runs {},\n    fail: u32 = 0,")
    add_part(tree, "pudiff.part", "pudiff.blood")


def putest(tree):
    """Adds the `putest SEED N` command."""
    add_part(tree, "putest.part", "putest.blood")
    tree.sub("main.blood", '        let vectors: bool = args.len() == 2u64 && args[0u64] == "vectors"\n',
             """        if args.len() == 3u64 && args[0u64] == "putest" {
            return putest(std.num.parse_u64(args[1u64]) ?? 1u64, std.num.parse_u64(args[2u64]) ?? 0u64)
        }
        let vectors: bool = args.len() == 2u64 && args[0u64] == "vectors"
""")


def bad_pudiff(tree):
    """After `pudiff`: a change to the user permissions alone is missed."""
    tree.sub("pudiff.blood", "if m.runs.val[i.to_u64()] != v {",
             "if (m.runs.val[i.to_u64()] & 0xFFu32) != (v & 0xFFu32) {")


def putimes(tree):
    """One word read and one written per page when the access times follow the maps."""
    text = tree.read("mem.blood")
    a, b = e1.functions(text)["update_region_timings"]
    body = text[a:b]
    start = body.index("    for i in start..end {")
    body = body[:start] + """    for i in start..end {
        let pu: u8 = pu_priv_[i]
        // the four bus times, each doubled within its byte
        let bus: u32 = (std.bytes.load_u32_le(bus9_, (i >> 2u64) * 4u64) << 1u32) & 0xFEFE_FEFEu32
        let code: u32 = if (pu & 0x40u8) != 0u8 { 0xFFu32 } else { (bus >> 16u32) & 0xFFu32 }
        let data: u32 = if (pu & 0x10u8) != 0u8 { 0x0103_0300u32 } else {
            ((bus & 0xFFu32) << 8u32) | (bus & 0x00FF_0000u32) | (bus & 0xFF00_0000u32)
        }
        std.bytes.store_u32_le_slice(mut mt, i * 4u64, data | code)
    }
}
"""
    tree.write("mem.blood", text[:a] + body + text[b:])


def watched(tree, policy):
    """A flag per arena page that keeps writes to it out of the cache, so each takes the
    original path: where a watchpoint or decoded-code invalidation would hook in. For
    measurement only; nothing is done on the slow path but count it. After `arena`."""
    tree.sub("mem.blood", "    fail: u32 = 0,",
             "    watch: Vec<u8> = watch_%s(),\n    watch_hits: u64 = 0,\n    fail: u32 = 0," % policy)
    a = {"none": (0, 0), "dtcm": (0x420, 0x424), "main": (0, 0x400), "all": (0, 0x424), "code": (0, 0)}[policy]
    text = tree.read("mem.blood")
    tree.write("mem.blood", text + """
@overflow(wrap)
fn watch_%s() -> Vec<u8> {
    let v: Vec<u8> = zeros(0x424u64)
    for i in %du64..%du64 { v[i] = 1u8 }
    v
}
""" % (policy, a[0], a[1]))
    for head in ("    if base == TLB_NONE { return }\n    let times: u32 = 0x01_0101u32\n",
                 "    if base == TLB_NONE { return }\n    let at: u64 = (page >> 15u32)"):
        line = head.split("\n")[0] + "\n"
        tree.sub("tlb.blood", head, head.replace(
            line, line + "    if write && m.watch[(base >> 12u32).to_u64()] != 0u8 {\n"
                         "        m.watch_hits += 1u64\n        return\n    }\n"))
    tree.sub("main.blood", "    let sum: u64 = scan(m)",
             "    std.sys.Stdio.eprintln(\"watched writes: ${m.watch_hits}\")\n    let sum: u64 = scan(m)")


def watch_none(tree): watched(tree, "none")
def watch_dtcm(tree): watched(tree, "dtcm")
def watch_main(tree): watched(tree, "main")
def watch_all(tree): watched(tree, "all")


def watch_code(tree):
    """As above, over the pages that have been jumped to."""
    watched(tree, "code")
    core = tree.read("core.blood")
    for name, base in (("jump9", "tlb_base9"), ("jump7", "tlb_base7")):
        a, b = e1.functions(core)[name]
        body = core[a:b].rstrip()
        body = body[:-1] + """    let at: u32 = %s(m, addr & 0xFFFF_F000u32)
    if at != TLB_NONE && m.watch[(at >> 12u32).to_u64()] == 0u8 {
        m.watch[(at >> 12u32).to_u64()] = 1u8
        tlb_flush(mut m)
    }
}
""" % base
        core = core[:a] + body + core[b:]
    tree.write("core.blood", core)


def noearly(tree):
    """After `flags`: every condition goes through the table, with no test for "always" first."""
    tree.sub("flags.blood", "    if cond == 14u32 { return true }\n", "")


def stale_tag(tree):
    """After `usertag`: a mode change does not change the key."""
    tree.sub("core.blood", "        c.tag = if c.user_map { 3u32 } else { 1u32 }\n", "")


def stale_exec(tree):
    """After `jumpfast`: the page last checked for execution is never forgotten."""
    tree.sub("tlb.blood", "    m.exec_ok = 0u32\n", "")


def bad_blockpage(tree):
    """After `block`: a block may run off the end of its page."""
    tree.sub("block.blood", "if ((first ^ (first + ((count - 1u32) << 2u32))) & 0xFFFF_F000u32) != 0u32 { return TLB_NONE }",
             "if count > 16u32 { return TLB_NONE }")


def bad_blocktime(tree):
    """After `block`: one sequential word too many."""
    tree.sub("block.blood", "(count - 1u32) * (times >> 16u32)", "count * (times >> 16u32)")


def stale_code7(tree):
    """After `cyc7`."""
    tree.sub("mem.blood", "    set_code7(mut m, m.code7_index, m.code7_thumb)\n}\n", "}\n")


OURS = {f.__name__: f for f in (tlb, tlb64, tlb1k, tlbstats, gated, arena, usertag, inlineslow, lazy, block, flags, flagscv, condfirst, jumpfast, cyc9, cyc7, pudiff, putimes, putest, bad_pudiff, watch_none, watch_dtcm, watch_main, watch_all, watch_code, noearly, stale_tag, stale_code7, stale_exec, bad_blockpage, bad_blocktime, stale_dtcm, stale_wram, stale_pu, stale_time7, stale_mode)}


def main():
    out, names = sys.argv[1], sys.argv[2:]
    e1.VARIANTS.update(OURS)
    sys.argv = [sys.argv[0], out] + BEFORE + names + AFTER
    e1.main()


if __name__ == "__main__":
    main()
