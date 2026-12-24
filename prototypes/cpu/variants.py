#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes a copy of this package with named changes applied, to measure one against another.

    ./variants.py OUTDIR [NAME...]

The package here is the reference; each NAME is one change to it. OUTDIR is replaced.
Build the copy as usual. A change that no longer matches the source is an error.
"""
import os
import re
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


class Tree:
    def __init__(self, root):
        self.root = root

    def read(self, name):
        with open(os.path.join(self.root, name)) as f:
            return f.read()

    def write(self, name, text):
        with open(os.path.join(self.root, name), "w") as f:
            f.write(text)

    def sub(self, name, old, new, count=1):
        text = self.read(name)
        found = text.count(old)
        assert found == count, f"{name}: {found} of {old!r}, wanted {count}"
        self.write(name, text.replace(old, new))

    def files(self):
        return sorted(f for f in os.listdir(self.root) if f.endswith(".blood"))


def add_attr(tree, attr, functions):
    """Puts `attr` on each function named."""
    for name, fns in functions.items():
        text = tree.read(name)
        for fn in fns:
            text, n = re.subn(rf"(?m)^((?:@[^\n]*\n)*)((?:pub )?fn {fn}\()", rf"\1{attr}\n\2", text)
            assert n == 1, f"{name}: fn {fn} matched {n} times"
        text = re.sub(rf"(?m)^{re.escape(attr)}\n((?:@[^\n]*\n)*){re.escape(attr)}\n", rf"{attr}\n\1", text)
        tree.write(name, text)


def inline(tree):
    """`@inline` on what runs for nearly every instruction."""
    add_attr(tree, "@inline", {
        "core.blood": ["code_read32_9", "add_c", "add_ci", "add_cdi", "add_cd", "t7", "pu_bits", "check_cond",
                       "set_nz", "set_nzcv", "set_c"],
        "bus.blood": ["load", "store", "set_reg", "allowed", "bus7_read16", "bus7_read32", "read8", "read16",
                      "read32", "write8", "write16", "write32"],
        "decode.blood": ["run_arm", "run_thumb"],
    })


def arrays(tree):
    """Main RAM, the WRAMs and the TCMs as inline arrays, so masked indexes need no check."""
    for name, size in (("main", 0x400000), ("swram", 0x8000), ("wram7", 0x10000), ("itcm", 0x8000),
                       ("dtcm", 0x4000)):
        shown = {0x400000: "0x40_0000", 0x8000: "0x8000", 0x10000: "0x1_0000", 0x4000: "0x4000"}[size]
        tree.sub("mem.blood", f"    {name}: Vec<u8> = zeros({shown}u64),", f"    {name}: [u8; {size}] = [0u8; {size}],")
        tree.sub("main.blood", f"xxh64(m.{name}.view_of())", f"xxh64(m.{name}[0u64..{size}u64])")
        tree.sub("state.blood", f"copy_into(mut m.{name}.view_of_mut(),", f"copy_into(mut m.{name}[0u64..{size}u64],")
    text = tree.read("bus.blood")
    text = text.replace("fn store(mut ram: Vec<u8>,", "fn store(mut ram: [u8],")
    text = text.replace("fn load(ram: Vec<u8>,", "fn load(ram: [u8],")
    tree.write("bus.blood", text)
    add_attr(tree, "@inline", {"bus.blood": ["load", "store"]})


def attention(tree):
    """One test for halt and interrupt after each instruction."""
    old = """        c.count += 1u64
        if c.halted != 0u32 {
            if c.halted == 1u32 && c.ts < c.target { c.ts = c.target }
            break
        }
        if c.irq != 0u32 { trigger_irq(mut c, mut m) }
"""
    new = """        c.count += 1u64
        if (c.halted | c.irq) != 0u32 {
            if c.halted != 0u32 {
                if c.halted == 1u32 && c.ts < c.target { c.ts = c.target }
                break
            }
            trigger_irq(mut c, mut m)
        }
"""
    tree.sub("core.blood", old, new, 2)


def allwrap(tree):
    """No overflow checks anywhere: `@overflow(wrap)` on every function."""
    for name in tree.files():
        if name == "package.blood":
            continue
        text = tree.read(name)
        out, attrs = [], []
        for line in text.split("\n"):
            if line.startswith("@"):
                attrs.append(line)
                continue
            if re.match(r"(pub )?fn ", line) and "@overflow(wrap)" not in attrs:
                out.append("@overflow(wrap)")
            out += attrs
            attrs = []
            out.append(line)
        tree.write(name, "\n".join(out + attrs))


def hist(tree):
    """Not a speed variant: counts executions per decode index, printed by `bench`."""
    tree.sub("mem.blood", "    fail: u32 = 0,", "    hist: Vec<u64> = zeros64(5122u64),\n    fail: u32 = 0,")
    tree.sub("mem.blood", "fn zeros(n: u64)", """fn zeros64(n: u64) -> Vec<u64> {
    let v: Vec<u64> = Vec.new()
    for _ in 0u64..n { v.push(0u64) }
    v
}

fn zeros(n: u64)""")
    tree.sub("core.blood", "run_thumb((c.cur >> 6u32) & 0x3FFu32, mut c, mut m)",
             "m.hist[4096u64 + ((c.cur >> 6u32) & 0x3FFu32).to_u64()] += 1u64\n            run_thumb((c.cur >> 6u32) & 0x3FFu32, mut c, mut m)", 2)
    tree.sub("core.blood", "                run_arm(((c.cur >> 4u32)", "                m.hist[(((c.cur >> 4u32) & 0xFu32) | ((c.cur >> 16u32) & 0xFF0u32)).to_u64()] += 1u64\n                run_arm(((c.cur >> 4u32)", 2)
    tree.sub("core.blood", "                a_blx_imm(mut c, mut m)", "                m.hist[5120u64] += 1u64\n                a_blx_imm(mut c, mut m)")
    tree.sub("main.blood", "    let sum: u64 = scan(m)", """    for i in 0u64..m.hist.len() {
        let n: u64 = m.hist[i]
        if n != 0u64 { std.sys.Stdio.eprintln("hist $i $n") }
    }
    let sum: u64 = scan(m)""")


def functions(text):
    """The top-level functions of a file: name -> (start, end) of the text, attributes included."""
    out = {}
    lines = text.split("\n")
    starts = [0]
    for line in lines:
        starts.append(starts[-1] + len(line) + 1)
    i = 0
    while i < len(lines):
        m = re.match(r"(?:pub )?fn (\w+)[(<]", lines[i])
        if not m:
            i += 1
            continue
        first = i
        while first > 0 and lines[first - 1].startswith("@"):
            first -= 1
        depth, opened, j = 0, False, i
        while True:
            code = re.sub(r'"(?:\\.|[^"\\])*"', '""', lines[j].split("//")[0])
            depth += code.count("{") - code.count("}")
            opened = opened or "{" in code
            if opened and depth == 0:
                break
            j += 1
        out[m.group(1)] = (starts[first], starts[j + 1])
        i = j + 1
    return out


BY_CPU = r"c\.num (==|!=) ([01])u32"


def percpu(tree):
    """A copy of everything that asks which CPU it is running for, one per CPU."""
    bodies = {}
    for name in tree.files():
        text = tree.read(name)
        for fn, (a, b) in functions(text).items():
            bodies[fn] = (name, text[a:b])
    calls = {fn: {g for g in re.findall(r"(?<![.\w])(\w+)\(", body.split("{", 1)[1]) if g in bodies}
             for fn, (_, body) in bodies.items()}

    def reach(start):
        seen, todo = set(), [start]
        while todo:
            fn = todo.pop()
            if fn not in seen:
                seen.add(fn)
                todo += calls[fn]
        return seen

    running = reach("execute9") | reach("execute7")
    split = {fn for fn in running if re.search(BY_CPU, bodies[fn][1])}
    while True:
        more = {fn for fn in running if calls[fn] & split} - split
        if not more:
            break
        split |= more

    def specialise(body, num):
        def known(m):
            return "true" if (int(m.group(2)) == num) == (m.group(1) == "==") else "false"

        body = re.sub(BY_CPU, known, body)
        return re.sub(r"(?<![.\w])(\w+)\(", lambda m: f"{m.group(1)}__{9 if num == 0 else 7}("
                      if m.group(1) in split else m.group(0), body)

    for name in tree.files():
        text = tree.read(name)
        spans = functions(text)
        extra = []
        for fn, (a, b) in sorted(spans.items(), key=lambda kv: -kv[1][0]):
            if fn not in split:
                continue
            body = text[a:b]
            if fn in ("execute9", "execute7"):
                head, rest = body.split("{", 1)
                text = text[:a] + head + "{" + specialise(rest, 0 if fn == "execute9" else 1) + text[b:]
                continue
            head, rest = body.split("{", 1)
            for num, tag in ((0, 9), (1, 7)):
                renamed = re.sub(rf"fn {fn}\(", f"fn {fn}__{tag}(", head)
                extra.append(renamed + "{" + specialise(rest, num))
        tree.write(name, text + "\n" + "\n".join(extra))


FETCH = """
@overflow(wrap)
@inline
fn fetch9(mut c: Cpu, mut m: Mem, addr: u32) -> u32 {
    if c.code_kind == 1u32 && addr >= m.itcm_size {
        let cc: i32 = c.region_code_cycles
        c.code_cycles = if cc == 0xFFi32 { if (addr & 0x1Fu32) == 0u32 { 3i32 } else { 1i32 } } else { cc }
        return std.bytes.load_u32_le(m.main, (addr & 0x3F_FFFCu32).to_u64())
    }
    code_read32_9(mut c, mut m, addr, false)
}

@overflow(wrap)
@inline
fn fetch7_32(mut c: Cpu, mut m: Mem, addr: u32) -> u32 {
    if (addr >> 24u32) == 2u32 { return std.bytes.load_u32_le(m.main, (addr & 0x3F_FFFCu32).to_u64()) }
    if (addr & 0xFF80_0000u32) == 0x0380_0000u32 { return std.bytes.load_u32_le(m.wram7, (addr & 0xFFFCu32).to_u64()) }
    bus7_read32(mut c, mut m, addr)
}

@overflow(wrap)
@inline
fn fetch7_16(mut c: Cpu, mut m: Mem, addr: u32) -> u32 {
    if (addr >> 24u32) == 2u32 { return std.bytes.load_u16_le(m.main, (addr & 0x3F_FFFEu32).to_u64()).to_u32() }
    if (addr & 0xFF80_0000u32) == 0x0380_0000u32 { return std.bytes.load_u16_le(m.wram7, (addr & 0xFFFEu32).to_u64()).to_u32() }
    bus7_read16(mut c, mut m, addr)
}
"""


def codeptr(tree):
    """Fetch goes straight to main RAM (and the ARM7's own WRAM) without the bus decode."""
    tree.sub("core.blood", "code_read32_9(mut c, mut m, c.r[15u64], false)", "fetch9(mut c, mut m, c.r[15u64])", 2)
    tree.sub("core.blood", "bus7_read16(mut c, mut m, c.r[15u64])", "fetch7_16(mut c, mut m, c.r[15u64])")
    tree.sub("core.blood", "bus7_read32(mut c, mut m, c.r[15u64])", "fetch7_32(mut c, mut m, c.r[15u64])")
    tree.write("core.blood", tree.read("core.blood") + FETCH)


PAGES = """
/// One word per 4 KiB page for the ARM9's data accesses: what is there (1 main RAM, 2 DTCM,
/// 3 ITCM, 0 anything else), whether privileged code may read and write it, and the 16- and
/// 32-bit times.
@overflow(wrap)
pub fn build_pt(mut m: Mem) {
    for p in 0u64..0x10_0000u64 {
        let addr: u32 = p.to_u32() << 12u32
        let kind: u32 = if addr < m.itcm_size { 3u32 }
            else if (addr & m.dtcm_mask) == m.dtcm_base { 2u32 }
            else if (addr >> 24u32) == 2u32 { 1u32 }
            else { 0u32 }
        let pu: u32 = (m.pu_priv[p].to_u32() & 3u32) << 8u32
        let t16: u32 = m.mt9[p * 4u64 + 1u64].to_u32() << 16u32
        let t32: u32 = m.mt9[p * 4u64 + 2u64].to_u32() << 24u32
        m.pt9[p] = kind | pu | t16 | t32
    }
}
"""

READ_FAST = """    let addr: u32 = target
    if c.num == 0u32 {
        if !c.user_map {
            let e: u32 = m.pt9[(addr >> 12u32).to_u64()]
            if (e & 0x100u32) != 0u32 {
                let at: u32 = addr & ~(size - 1u32)
                if (e & 0xFFu32) == 1u32 {
                    c.data_region = addr
                    c.data_cycles = ((e >> (if size == 4u32 { 24u32 } else { 16u32 })) & 0xFFu32).to_i32()
                    return load(m.main, (at & 0x3F_FFFFu32).to_u64(), size).to_u64()
                }
                if (e & 0xFFu32) == 2u32 {
                    c.data_region = addr
                    c.data_cycles = 1i32
                    return load(m.dtcm, (at & 0x3FFFu32).to_u64(), size).to_u64()
                }
            }
        }
        if !allowed(mut c, mut m, addr, 1u8) { return ABORTED }
"""

WRITE_FAST = """    let addr: u32 = target
    if c.num == 0u32 {
        if !c.user_map {
            let e: u32 = m.pt9[(addr >> 12u32).to_u64()]
            if (e & 0x200u32) != 0u32 {
                let at: u32 = addr & ~(size - 1u32)
                if (e & 0xFFu32) == 1u32 {
                    c.data_region = addr
                    c.data_cycles = ((e >> (if size == 4u32 { 24u32 } else { 16u32 })) & 0xFFu32).to_i32()
                    store(mut m.main, (at & 0x3F_FFFFu32).to_u64(), size, val)
                    return
                }
                if (e & 0xFFu32) == 2u32 {
                    c.data_region = addr
                    c.data_cycles = 1i32
                    store(mut m.dtcm, (at & 0x3FFFu32).to_u64(), size, val)
                    return
                }
            }
        }
        if !allowed(mut c, mut m, addr, 2u8) { return }
"""


def pagetable(tree):
    """Data accesses to main RAM and DTCM through a table per page."""
    tree.sub("mem.blood", "    fail: u32 = 0,", "    pt9: Vec<u32> = zeros32(0x10_0000u64),\n    fail: u32 = 0,")
    tree.sub("mem.blood", "fn zeros(n: u64)", """fn zeros32(n: u64) -> Vec<u32> {
    let v: Vec<u32> = Vec.new()
    for _ in 0u64..n { v.push(0u32) }
    v
}

fn zeros(n: u64)""")
    tree.write("mem.blood", tree.read("mem.blood") + PAGES)
    tree.sub("bus.blood", """    let addr: u32 = target
    if c.num == 0u32 {
        if !allowed(mut c, mut m, addr, 1u8) { return ABORTED }
""", READ_FAST)
    tree.sub("bus.blood", """    let addr: u32 = target
    if c.num == 0u32 {
        if !allowed(mut c, mut m, addr, 2u8) { return }
""", WRITE_FAST)
    # CP15 0x7xx is cache maintenance and halt: nothing to rebuild
    tree.sub("cp15.blood", """        _ => {},   // cache maintenance and debug registers
    }
""", """        _ => {},   // cache maintenance and debug registers
    }
    if (id >> 8u32) != 7u32 { build_pt(mut m) }
""")
    tree.sub("state.blood", """    update_pu_regions(mut m, true)

    load_cpu""", """    update_pu_regions(mut m, true)
    build_pt(mut m)

    load_cpu""")


def views(tree):
    """The protection unit's rebuild loops take each table's view once, not at every store."""
    text = tree.read("mem.blood")
    a, b = functions(text)["update_region_timings"]
    body = text[a:b]
    head, rest = body.split("{\n", 1)
    for name in ("pu_priv", "bus9"):
        rest = rest.replace(f"m.{name}[", f"{name}_[")
    rest = rest.replace("m.mt9[", "mt[")
    takes = ("    let pu_priv_: [u8] = m.pu_priv.view_of()\n    let bus9_: [u8] = m.bus9.view_of()\n"
             "    let mt: [u8] = m.mt9.view_of_mut()\n")
    tree.write("mem.blood", text[:a] + head + "{\n" + takes + rest + text[b:])
    tree.sub("mem.blood", """    for i in start.to_u64()..last {
        m.pu_user[i] = user
        m.pu_priv[i] = priv_
    }
""", """    {
        let user_: [u8] = m.pu_user.view_of_mut()
        let privs_: [u8] = m.pu_priv.view_of_mut()
        for i in start.to_u64()..last {
            user_[i] = user
            privs_[i] = priv_
        }
    }
""")
    for value in ("mask", "0u8"):
        old = f"""for i in 0u64..0x10_0000u64 {{
            m.pu_user[i] = {value}
            m.pu_priv[i] = {value}
        }}
"""
        new = f"""let user_: [u8] = m.pu_user.view_of_mut()
        let privs_: [u8] = m.pu_priv.view_of_mut()
        for i in 0u64..0x10_0000u64 {{
            user_[i] = {value}
            privs_[i] = {value}
        }}
"""
        tree.sub("mem.blood", old, new)


def fntable(tree):
    """Dispatch through tables of functions instead of the two `match`es."""
    decode = tree.read("decode.blood")
    head = decode[:decode.index("pub fn run_arm")]
    tables = []
    for fn, table in (("run_arm", "arm_table"), ("run_thumb", "thumb_table")):
        a, b = functions(decode)[fn]
        names = re.findall(r"(?:\d+u32|_) => (\w+)\(mut c, mut m\),", decode[a:b])
        pieces = [names[i:i + 512] for i in range(0, len(names), 512)]
        for k, piece in enumerate(pieces):
            pushes = "".join(f"    t.push(move {n})\n" for n in piece)
            tables.append(f"fn {table}_{k}(mut t: Vec<fn(mut Cpu, mut Mem)>) {{\n{pushes}}}\n")
        fill = "".join(f"    {table}_{k}(mut t)\n" for k in range(len(pieces)))
        tables.append(f"pub fn {table}() -> Vec<fn(mut Cpu, mut Mem)> {{\n    let t: Vec<fn(mut Cpu, mut Mem)> = Vec.new()\n{fill}    t\n}}\n")
    tree.write("decode.blood", head + "\n".join(tables))

    tab = "arm: Vec<fn(mut Cpu, mut Mem)>, thumb: Vec<fn(mut Cpu, mut Mem)>"
    core = tree.read("core.blood")
    for n in (9, 7):
        core = core.replace(f"pub fn execute{n}(mut c: Cpu, mut m: Mem) {{", f"pub fn execute{n}(mut c: Cpu, mut m: Mem, {tab}) {{")
    core = core.replace("run_thumb((c.cur >> 6u32) & 0x3FFu32, mut c, mut m)",
                        "let f = thumb[((c.cur >> 6u32) & 0x3FFu32).to_u64()]\n            f(mut c, mut m)")
    core = core.replace("run_arm(((c.cur >> 4u32) & 0xFu32) | ((c.cur >> 16u32) & 0xFF0u32), mut c, mut m)",
                        "let f = arm[(((c.cur >> 4u32) & 0xFu32) | ((c.cur >> 16u32) & 0xFF0u32)).to_u64()]\n                f(mut c, mut m)")
    tree.write("core.blood", core)
    tree.sub("replay.blood", "fn run_turn(mut c: Cpu, mut m: Mem) {", f"fn run_turn(mut c: Cpu, mut m: Mem, {tab}) {{")
    tree.sub("replay.blood", "execute9(mut c, mut m) } else { execute7(mut c, mut m) }",
             "execute9(mut c, mut m, arm, thumb) } else { execute7(mut c, mut m, arm, thumb) }")
    tree.sub("replay.blood", "mut m: Mem, frame: u64) -> bool {", f"mut m: Mem, frame: u64, {tab}) -> bool {{")
    tree.sub("replay.blood", "run_turn(mut c9, mut m)", "run_turn(mut c9, mut m, arm, thumb)")
    tree.sub("replay.blood", "run_turn(mut c7, mut m)", "run_turn(mut c7, mut m, arm, thumb)")
    main = tree.read("main.blood")
    main = main.replace("    let c7: Cpu = Cpu {}\n", "    let c7: Cpu = Cpu {}\n    let arm = arm_table()\n    let thumb = thumb_table()\n")
    main = main.replace("run_frame(mut c9, mut c7, mut m, frame)", "run_frame(mut c9, mut c7, mut m, frame, arm, thumb)")
    main = main.replace("run_frame(mut c9, mut c7, mut m, first + done)", "run_frame(mut c9, mut c7, mut m, first + done, arm, thumb)")
    tree.write("main.blood", main)
    tree.sub("vectors.blood", "mut c9: Cpu, mut c7: Cpu, mut m: Mem) -> Result {",
             f"mut c9: Cpu, mut c7: Cpu, mut m: Mem, {tab}) -> Result {{")
    tree.sub("vectors.blood", "execute9(mut c9, mut m)", "execute9(mut c9, mut m, arm, thumb)")
    tree.sub("vectors.blood", "execute7(mut c7, mut m)", "execute7(mut c7, mut m, arm, thumb)")
    tree.sub("vectors.blood", "profile_at, mut c9, mut c7, mut m)", "profile_at, mut c9, mut c7, mut m, arm, thumb)", 2)
    tree.sub("vectors.blood", "mut groups: Vec<Group>, mut passed: u64) {",
             f"mut groups: Vec<Group>, mut passed: u64, {tab}) {{")
    text = tree.read("vectors.blood")
    text, n = re.subn(r"(?<![\w])(?<!fn )check_block\(([^()]*)\)", r"check_block(\1, arm, thumb)", text)
    assert n >= 1
    tree.write("vectors.blood", text)
    tree.sub("vectors.blood", "    let c7: Cpu = Cpu {}\n",
             "    let c7: Cpu = Cpu {}\n    let arm = arm_table()\n    let thumb = thumb_table()\n")


def always(tree):
    """`@inline(always)` in place of `@inline`."""
    for name in tree.files():
        tree.write(name, tree.read(name).replace("@inline\n", "@inline(always)\n"))


SLICE_TAIL = """        c.count += 1u64
        if c.halted != 0u32 {
            if c.halted == 1u32 && c.ts < c.target { c.ts = c.target }
            break
        }
        if c.irq != 0u32 { trigger_irq(mut c, mut m) }
        c.ts += c.cycles.to_i64().to_u64()
        c.cycles = 0i32
    }
"""

SLICE_NEW = """        c.count += 1u64
        n = c.cycles
        c.ts += n.to_i64().to_u64()
        c.cycles = 0i32
        if c.ts >= c.target { break }
        }
        if c.kicked {
            // the last instruction halted or raised something: take its cycles back and
            // do what the reference does after it
            c.kicked = false
            c.target = c.saved
            c.ts -= n.to_i64().to_u64()
            c.cycles = n
            if c.halted != 0u32 {
                if c.halted == 1u32 && c.ts < c.target { c.ts = c.target }
                break
            }
            if c.irq != 0u32 { trigger_irq(mut c, mut m) }
            c.ts += c.cycles.to_i64().to_u64()
            c.cycles = 0i32
        }
    }
"""

KICK = """
/// Ends the inner loop after the instruction that is running. The target is kept in `saved`.
@cold
pub fn kick(mut c: Cpu) {
    if c.kicked { return }
    c.kicked = true
    c.saved = c.target
    c.target = 0u64
}
"""


def slicecheck(tree):
    """No halt or interrupt test per instruction: whatever sets one lowers the target, so
    the loop's own test ends it. Not with `attention`."""
    tree.sub("core.blood", "    if !enter(mut c, mut m) { return }\n    while c.ts < c.target {\n",
             "    if !enter(mut c, mut m) { return }\n    let n: i32 = 0i32\n    while c.ts < c.target {\n"
             "        if (c.halted | c.irq) != 0u32 { kick(mut c) }\n        while true {\n", 2)
    tree.sub("core.blood", SLICE_TAIL, SLICE_NEW, 2)
    tree.sub("core.blood", "    count: u64 = 0,", "    kicked: bool = false,\n    saved: u64 = 0,\n    count: u64 = 0,")
    tree.write("core.blood", tree.read("core.blood") + KICK)
    tree.sub("bus.blood", "1u32 => c.irq = (val & 0xFFu64).to_u32(),",
             "1u32 => { c.irq = (val & 0xFFu64).to_u32(); kick(mut c) },")
    tree.sub("bus.blood", "2u32 => c.halted = (val & 0xFFu64).to_u32(),",
             "2u32 => { c.halted = (val & 0xFFu64).to_u32(); kick(mut c) },")
    tree.sub("bus.blood", "3u32 => c.target = val,", "3u32 => if c.kicked { c.saved = val } else { c.target = val },")
    tree.sub("bus.blood", "    c.target = 0u64\n}", "    c.target = 0u64\n    c.saved = 0u64\n}")
    tree.sub("cp15.blood", "0x704u32 | 0x782u32 => c.halted = 1u32,",
             "0x704u32 | 0x782u32 => { c.halted = 1u32; kick(mut c) },")


HOOK_WRAPPERS = """
@overflow(wrap)
@inline
fn data_read(mut c: Cpu, mut m: Mem, target: u32, size: u32) -> u64 {
    let v: u64 = data_read_raw(mut c, mut m, target, size)
    if (m.watch_pages[(target >> 12u32).to_u64()] & W_READ) != 0u8 && v != ABORTED {
        watch_access(c, mut m, W_READ, target & ~(size - 1u32), size, v.to_u32())
    }
    v
}

@overflow(wrap)
@inline
fn data_write(mut c: Cpu, mut m: Mem, target: u32, size: u32, val: u32) {
    if (m.watch_pages[(target >> 12u32).to_u64()] & W_WRITE) != 0u8
        && (c.num != 0u32 || (pu_bits(c, m, target) & 2u8) != 0u8) {
        watch_access(c, mut m, W_WRITE, target & ~(size - 1u32), size, val)
    }
    data_write_raw(mut c, mut m, target, size, val)
}

@overflow(wrap)
pub fn read32s(mut c: Cpu, mut m: Mem, target: u32) -> u32 {
    let v: u32 = read32s_raw(mut c, mut m, target)
    if (m.watch_pages[(target >> 12u32).to_u64()] & W_READ) != 0u8 {
        watch_access(c, mut m, W_READ, target & ~3u32, 4u32, v)
    }
    v
}

@overflow(wrap)
pub fn write32s(mut c: Cpu, mut m: Mem, target: u32, val: u32) {
    if (m.watch_pages[(target >> 12u32).to_u64()] & W_WRITE) != 0u8 {
        watch_access(c, mut m, W_WRITE, target & ~3u32, 4u32, val)
    }
    write32s_raw(mut c, mut m, target, val)
}
"""

HOOK_ARGS = """
fn load_hooks(args: [str], mut c9: Cpu, mut c7: Cpu, mut m: Mem) needs { std.sys.Fs } fails { std.sys.IoError } {
    for i in 5u64..args.len() {
        if args[i] == "--hooks" && i + 1u64 < args.len() {
            let spec: Vec<u8> = std.sys.Fs.read(args[i + 1u64])?
            install_hooks(spec, mut c9, mut c7, mut m)
        }
    }
}

/// `--hooks SPEC OUT`: what the hooks reported goes to OUT.
fn save_hits(args: [str], m: Mem) needs { std.sys.Fs } fails { std.sys.IoError } {
    for i in 5u64..args.len() {
        if args[i] == "--hooks" && i + 2u64 < args.len() {
            let text = m.hits.view_of()
            let out: Vec<u8> = Vec.new()
            for k in 0u64..text.len() { out.push(text[k]) }
            std.sys.Fs.write(args[i + 2u64], out)?
        }
    }
}
"""


def hooks(tree):
    """Execute hooks and watchpoints (hooks.part). Needs `slicecheck` first."""
    shutil.copy(os.path.join(HERE, "hooks.part"), os.path.join(tree.root, "hooks.blood"))
    tree.sub("core.blood", "    kicked: bool = false,", "    kicked: bool = false,\n    hooked: u32 = 0,")
    tree.sub("core.blood", "        if (c.halted | c.irq) != 0u32 { kick(mut c) }\n",
             "        if (c.halted | c.irq | c.hooked) != 0u32 {\n"
             "            if c.hooked != 0u32 { exec_check(c, mut m) }\n"
             "            kick(mut c)\n        }\n", 2)
    tree.sub("mem.blood", "    fail: u32 = 0,",
             "    watch_pages: [u8; 1048576] = [0u8; 1048576],\n    watches: Vec<Watch> = Vec.new(),\n"
             "    exec_pages: Vec<u8> = zero_pages(),\n    exec_addr: Vec<u32> = Vec.new(),\n"
             "    exec_cpu: Vec<u32> = Vec.new(),\n    hits: std.bytes.Bytes = std.bytes.Bytes.new(),\n    fail: u32 = 0,")
    tree.sub("bus.blood", "fn data_read(mut c: Cpu", "fn data_read_raw(mut c: Cpu")
    tree.sub("bus.blood", "fn data_write(mut c: Cpu", "fn data_write_raw(mut c: Cpu")
    tree.sub("bus.blood", "pub fn read32s(mut c: Cpu", "fn read32s_raw(mut c: Cpu")
    tree.sub("bus.blood", "pub fn write32s(mut c: Cpu", "fn write32s_raw(mut c: Cpu")
    tree.sub("bus.blood", "    let size: u32 = bits >> 3u32\n",
             "    let size: u32 = bits >> 3u32\n"
             "    if (m.watch_pages[(addr >> 12u32).to_u64()] & W_WRITE) != 0u8 {\n"
             "        watch_device(mut m, cpu, addr & ~(size - 1u32), size, val)\n    }\n")
    tree.write("bus.blood", tree.read("bus.blood") + HOOK_WRAPPERS)
    tree.sub("main.blood", "    if !(setup(args, mut c9, mut c7, mut m)?) { return 1u8 }\n",
             "    if !(setup(args, mut c9, mut c7, mut m)?) { return 1u8 }\n    load_hooks(args, mut c9, mut c7, mut m)?\n", 2)
    tree.sub("main.blood", "    std.sys.Stdio.write_out(out.view_of())?\n    if status == 0u8",
             "    save_hits(args, m)?\n    std.sys.Stdio.write_out(out.view_of())?\n    if status == 0u8")
    tree.write("main.blood", tree.read("main.blood") + HOOK_ARGS)


VARIANTS = {f.__name__: f for f in (inline, always, arrays, attention, allwrap, codeptr, pagetable, fntable, percpu, slicecheck, hooks, views, hist)}


def main():
    out, names = os.path.abspath(sys.argv[1]), sys.argv[2:]
    assert out != HERE
    if os.path.exists(out):
        assert os.path.exists(os.path.join(out, ".variant")), f"{out} exists and is not a variant copy"
        shutil.rmtree(out)
    os.makedirs(out)
    for f in os.listdir(HERE):
        if f.endswith(".blood") and os.path.isfile(os.path.join(HERE, f)):
            shutil.copy(os.path.join(HERE, f), out)
    with open(os.path.join(out, ".variant"), "w") as f:
        f.write(" ".join(names) + "\n")
    for name in names:
        VARIANTS[name](Tree(out))


if __name__ == "__main__":
    main()
