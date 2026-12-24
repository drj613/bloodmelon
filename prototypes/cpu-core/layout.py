# SPDX-License-Identifier: GPL-3.0-or-later
"""Turns a generated copy of ../cpu-tight's line A, where all memory lives in one `Mem`
struct, into one where the core borrows its memory: every function that had `m` also takes
the buffers, as parameters of their own with their lengths stated.

    b1   RAM (main, ARM7 WRAM, shared WRAM, ITCM, DTCM) is one borrowed `[u8]`; the BIOS
         images and the derived tables stay in `Mem`
    b    one borrowed `[u8]` holds RAM, BIOS, the derived tables and the replayed log, so
         `Mem` holds no pointer at all
    d    the five memories are five borrowed `[u8]`, the rest a sixth
    e    as b, typed: a borrowed `@repr(C)` struct holding one fixed array, so one register

`a` is the unchanged copy. The lengths are stated with `requires` on every function that
takes a buffer, or (`--requires entry`) only on `dispatch`, the one the harness calls, so that
inside the core a slice is checked against the length it carries. The offsets below are fixed; RAM comes first and is all that a
snapshot has to copy.
"""
import re

RAM_LEN = 0x42_4000                     # main 4 MiB, ARM7 WRAM 64K, shared 32K, ITCM 32K, DTCM 16K
MAIN = (0x00_0000, 0x40_0000)
WRAM7 = (0x40_0000, 0x41_0000)
SWRAM = (0x41_0000, 0x41_8000)
ITCM = (0x41_8000, 0x42_0000)
DTCM = (0x42_0000, 0x42_4000)
TABLES = {                              # name: (at, end)
    "bios9": (0x42_4000, 0x42_5000),
    "bios7": (0x42_5000, 0x42_9000),
    "pu_priv": (0x43_0000, 0x53_0000),
    "pu_user": (0x53_0000, 0x63_0000),
    "mt9": (0x63_0000, 0xA3_0000),
    "bus9": (0xA3_0000, 0xB3_0000),
    "t7": (0xB3_0000, 0xBB_0000),
}
LOG_AT = 0xBB_0000
LOG_CAP = 0x500_0000                    # the replayed log: at most 80 MiB
ARENA_LEN = LOG_AT + LOG_CAP

# Harness functions: they make the console, so they take the buffers without having had `m`.
HARNESS = ("replay", "bench", "run_smc", "run_vectors", "tlbtest", "wintest")


def u(v):
    return f"{v}u64"


class Layout:
    """What the buffers are called, how long they are, and how to name a region of them."""

    def __init__(self, kind, stated="every"):
        self.kind = kind
        self.stated = stated
        if kind == "b1":
            self.params = [("ram", "[u8]", RAM_LEN)]
        elif kind == "b":
            self.params = [("ram", "[u8]", ARENA_LEN)]
        elif kind == "d":
            self.params = [(n, "[u8]", e - a) for n, (a, e) in
                           (("mram", MAIN), ("swram", SWRAM), ("wram7", WRAM7), ("itcm", ITCM), ("dtcm", DTCM))]
            self.params.append(("tab", "[u8]", ARENA_LEN - RAM_LEN))
        elif kind == "e":
            self.params = [("ar", "Arena", None)]
        else:
            raise ValueError(kind)
        self.full = kind != "b1"        # are the tables borrowed too?

    def decl(self, mut):
        return ", ".join(f"{'mut ' if mut else ''}{n}: {t}" for n, t, _ in self.params)

    def args(self, mut):
        return ", ".join(f"{'mut ' if mut else ''}{n}" for n, _, _ in self.params)

    def requires(self):
        return "".join(f" requires {n}.len() == {u(size)}" for n, _, size in self.params if size is not None)

    def whole(self, at, end):
        """A region of RAM or of the tables."""
        if self.kind == "d":
            if at < RAM_LEN:
                return {MAIN[0]: "mram", WRAM7[0]: "wram7", SWRAM[0]: "swram", ITCM[0]: "itcm",
                        DTCM[0]: "dtcm"}[at]
            return f"tab[{u(at - RAM_LEN)}..{u(end - RAM_LEN)}]"
        base = "ar.b" if self.kind == "e" else "ram"
        return f"{base}[{u(at)}..{u(end)}]"

    def table(self, name):
        return self.whole(*TABLES[name])

    def log(self):
        return self.whole(LOG_AT, ARENA_LEN)

    def ram(self):
        """All of RAM as one view (not for d, which has no such thing)."""
        return self.whole(0, RAM_LEN)


# ---- reading the source -----------------------------------------------------

def match_close(text, at):
    """`text[at]` is an opening bracket; the index of the one that closes it."""
    depth, i = 0, at
    while True:
        ch = text[i]
        if ch == '"':
            i += 1
            while text[i] != '"':
                i += 2 if text[i] == "\\" else 1
        elif ch == "/" and text[i + 1] == "/":
            i = text.index("\n", i)
            continue
        elif ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
            if depth == 0:
                return i
        i += 1


def arguments(text, open_at, close_at):
    """The spans of the top-level arguments or parameters between two parentheses."""
    out, depth, start, i = [], 0, open_at + 1, open_at + 1
    while i < close_at:
        ch = text[i]
        if ch == '"':
            i += 1
            while text[i] != '"':
                i += 2 if text[i] == "\\" else 1
        elif ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        elif ch == "," and depth == 0:
            out.append((start, i))
            start = i + 1
        i += 1
    if text[start:close_at].strip():
        out.append((start, close_at))
    return out


def definitions(text):
    """(name, index of the parameter list's "(", index of its ")") for every function."""
    for m in re.finditer(r"(?m)^(?:pub )?fn (\w+)(?:<[^(]*>)?\(", text):
        open_at = m.end() - 1
        yield m.group(1), open_at, match_close(text, open_at)


def body_start(text, close_at):
    """The "{" that opens the body of the function whose parameters end at `close_at`."""
    i = close_at + 1
    while True:
        if text[i] == "{":
            before = text[close_at:i].rstrip()
            if before.endswith("needs") or before.endswith("fails"):
                i = match_close(text, i) + 1
                continue
            return i
        i += 1


def targets(tree):
    """name -> (takes `mut m`, has an `m` at all) for every function that gets the buffers."""
    out = {}
    for f in tree.files():
        text = tree.read(f)
        for name, a, b in definitions(text):
            params = [text[x:y].strip() for x, y in arguments(text, a, b)]
            found = [p for p in params if re.fullmatch(r"(mut )?m: Mem", p)]
            if found:
                entry = (found[0].startswith("mut "), True)
            elif name in HARNESS:
                entry = (True, False)
            else:
                assert not any(re.search(r":\s*Mem\b", p) for p in params), (f, name, params)
                continue
            assert out.get(name, entry) == entry, name
            out[name] = entry
    return out


def thread(tree, lay, skip=()):
    """Adds the buffers to every target's parameters (with the `requires`) and to every call."""
    names = targets(tree)
    call = re.compile(r"(?<![.\w])(" + "|".join(sorted(names, key=len, reverse=True)) + r")\(")
    for f in tree.files():
        if f in skip:
            continue
        text = tree.read(f)
        edits = []                       # (position, text to insert)
        defs = {a: (name, b) for name, a, b in definitions(text)}
        for a, (name, b) in defs.items():
            if name not in names:
                continue
            mut, has_m = names[name]
            params = arguments(text, a, b)
            if has_m:
                at = next(y for x, y in params if re.fullmatch(r"(mut )?m: Mem", text[x:y].strip()))
                edits.append((at, ", " + lay.decl(mut)))
            else:
                edits.append((b, (", " if params else "") + lay.decl(mut)))
            if lay.requires() and lay.stated == "every":
                brace = body_start(text, b)
                edits.append((len(text[:brace].rstrip()), lay.requires()))
        for m in call.finditer(text):
            open_at = m.end() - 1
            line = text[text.rfind("\n", 0, m.start()) + 1:m.start()]
            if open_at in defs or "//" in line or line.count('"') % 2:
                continue
            mut, has_m = names[m.group(1)]
            close_at = match_close(text, open_at)
            params = arguments(text, open_at, close_at)
            if has_m:
                found = [y for x, y in params if re.fullmatch(r"(mut )?m", text[x:y].strip())]
                assert len(found) == 1, (f, text[m.start():close_at + 1])
                edits.append((found[0], ", " + lay.args(mut)))
            else:
                edits.append((close_at, (", " if params else "") + lay.args(mut)))
        for at, new in sorted(edits, reverse=True):
            text = text[:at] + new + text[at:]
        tree.write(f, text)
    return names


# ---- where the memory is ----------------------------------------------------

def rewrite_memory(tree, lay):
    """`m.ram`, and in the full layouts the tables and the log, become the borrowed buffers."""
    for f in tree.files():
        if f == "mem.blood":
            fields = tree.read(f)
            fields, n = re.subn(r"    ram: \[u8; 4341760\] = \[0u8; 4341760\],\n", "", fields)
            assert n == 1
            if lay.full:
                for name in TABLES:
                    fields, n = re.subn(rf"(?m)^    {name}: Vec<u8> = zeros\(\w+\),.*\n", "", fields)
                    assert n == 1, name
                fields, n = re.subn(r"(?m)^    log: Vec<u8> = Vec\.new\(\),\n", "    log_len: u64 = 0,\n", fields)
                assert n == 1
            tree.write(f, fields)
        text = tree.read(f)

        def region(m):
            at, end = int(m.group(1)), int(m.group(2))
            return lay.whole(at, end)

        text = re.sub(r"\bm\.ram\[(\d+)u64\.\.(\d+)u64\]", region, text)
        if lay.kind != "d":
            text = re.sub(r"\bm\.ram\b", lay.ram(), text)
        if lay.full:
            text = re.sub(r"\bm\.log\.len\(\)", "m.log_len", text)
            text = re.sub(r"\bm\.log\b", lambda _: lay.log(), text)
            for name in TABLES:
                text = re.sub(rf"\bm\.{name}(\.view_of(_mut)?\(\))?(?![\w(])", lambda _: lay.table(name), text)
            text = element_writes(text)
        tree.write(f, text)


def element_writes(text):
    """A region of a buffer is not a place, so `buf[a..b][i] = x` becomes `buf[a + (i)] = x`."""
    region = re.compile(r"\b(ram|ar\.b|tab)\[(\d+)u64\.\.(\d+)u64\]\[")
    edits = []
    for m in region.finditer(text):
        open_at = m.end() - 1
        close_at = match_close(text, open_at)
        if re.match(r"\s*([-+*|&^]|<<|>>)?=(?!=)", text[close_at + 1:]):
            index = text[open_at + 1:close_at]
            edits.append((m.start(), close_at + 1, f"{m.group(1)}[{m.group(2)}u64 + ({index})]"))
    for a, b, new in reversed(edits):
        text = text[:a] + new + text[b:]
    return text


# The protection rebuild takes views of three tables at once, two to read and one to write.
# Borrowed from one buffer they are one place, so these loops index the buffer instead.
def rebuild_loops(tree, lay):
    if not lay.full:
        return
    if lay.kind == "d":
        base, shift = "tab", RAM_LEN
    else:
        base, shift = ("ar.b" if lay.kind == "e" else "ram"), 0
    pu_priv, mt9, bus9, pu_user = (u(TABLES[n][0] - shift) for n in ("pu_priv", "mt9", "bus9", "pu_user"))
    tree.sub("mem.blood", """    let pu_priv_: [u8] = m.pu_priv.view_of()
    let bus9_: [u8] = m.bus9.view_of()
    let mt: [u8] = m.mt9.view_of_mut()
""", "")
    tree.sub("mem.blood", "        let pu: u8 = pu_priv_[i]\n", f"        let pu: u8 = {base}[{pu_priv} + i]\n")
    tree.sub("mem.blood", "load_u32_le(bus9_, (i >> 2u64) * 4u64)", f"load_u32_le({base}, {bus9} + (i >> 2u64) * 4u64)")
    tree.sub("mem.blood", "store_u32_le_slice(mut mt, i * 4u64, data | code)",
             f"store_u32_le_slice(mut {base}, {mt9} + i * 4u64, data | code)")
    tree.sub("pudiff.blood", """                let user_: [u8] = m.pu_user.view_of_mut()
                let privs_: [u8] = m.pu_priv.view_of_mut()
""", "")
    tree.sub("pudiff.blood", "                    user_[k] = user\n                    privs_[k] = priv_\n",
             f"                    {base}[{pu_user} + k] = user\n                    {base}[{pu_priv} + k] = priv_\n")


def log_and_bios(tree, lay):
    """The harness's loads: into the borrowed region instead of replacing a `Vec`."""
    if not lay.full:
        return
    log = lay.log()
    copy = (f"    if raw.len() > {u(LOG_CAP)} {{\n"
            "        std.sys.Stdio.eprintln(\"cpu: the log is too long for its region\")\n"
            "        return {bad}\n    }\n"
            f"    std.slice.copy_bytes(mut {lay.whole(LOG_AT, ARENA_LEN)}[0u64..raw.len()], raw.view_of())\n"
            "    m.log_len = raw.len()\n")
    if lay.kind == "d":
        copy = copy.replace(f"mut {log}[0u64..raw.len()]",
                            f"mut tab[{u(LOG_AT - RAM_LEN)}..{u(LOG_AT - RAM_LEN)} + raw.len()]")
    else:
        base = "ar.b" if lay.kind == "e" else "ram"
        copy = copy.replace(f"mut {log}[0u64..raw.len()]", f"mut {base}[{u(LOG_AT)}..{u(LOG_AT)} + raw.len()]")
    tree.sub("main.blood", "    m.log = std.sys.Fs.read(log_path)?\n",
             "    let raw: Vec<u8> = std.sys.Fs.read(log_path)?\n" + copy.replace("{bad}", "false"))
    tree.sub("smc.blood", "    m.log = log\n", "    let raw: Vec<u8> = log\n" + copy.replace("{bad}", "1u8"))
    tree.sub("main.blood", "fn read_bios(path: str, mut into: Vec<u8>)", "fn read_bios(path: str, mut into: [u8])")
    tree.sub("main.blood", "    into = raw\n", "    std.slice.copy_bytes(mut into, raw.view_of())\n")


def select_d(tree):
    """d has no one array, so a cached access chooses its memory by its offset."""
    five = "mram, swram, wram7, itcm, dtcm"
    mfive = "mut mram, mut swram, mut wram7, mut itcm, mut dtcm"
    for n in ("9", "7"):
        tree.sub("tlb.blood", f"fn tlb_load{n}(m: Mem, at: u32, size: u32) -> u32 {{ load(m.ram, at.to_u64(), size) }}",
                 f"fn tlb_load{n}(m: Mem, at: u32, size: u32) -> u32 {{ sel_load(m, at, size) }}")
        tree.sub("tlb.blood",
                 f"fn tlb_store{n}(mut m: Mem, at: u32, size: u32, val: u32) {{ store(mut m.ram, at.to_u64(), size, val) }}",
                 f"fn tlb_store{n}(mut m: Mem, at: u32, size: u32, val: u32) {{ sel_store(mut m, at, size, val) }}")
    tree.write("tlb.blood", tree.read("tlb.blood") + f"""
// `at` is an offset in the order the memories are numbered in; `m` is here only so that the
// buffers follow it.
@overflow(wrap)
@inline(always)
fn sel_load(m: Mem, at: u32, size: u32) -> u32 {{
    if at < {MAIN[1]}u32 {{ return load(mram, at.to_u64(), size) }}
    if at >= {DTCM[0]}u32 {{ return load(dtcm, (at - {DTCM[0]}u32).to_u64(), size) }}
    if at >= {ITCM[0]}u32 {{ return load(itcm, (at - {ITCM[0]}u32).to_u64(), size) }}
    if at >= {SWRAM[0]}u32 {{ return load(swram, (at - {SWRAM[0]}u32).to_u64(), size) }}
    load(wram7, (at - {WRAM7[0]}u32).to_u64(), size)
}}

@overflow(wrap)
@inline(always)
fn sel_store(mut m: Mem, at: u32, size: u32, val: u32) {{
    if at < {MAIN[1]}u32 {{ store(mut mram, at.to_u64(), size, val) }}
    else if at >= {DTCM[0]}u32 {{ store(mut dtcm, (at - {DTCM[0]}u32).to_u64(), size, val) }}
    else if at >= {ITCM[0]}u32 {{ store(mut itcm, (at - {ITCM[0]}u32).to_u64(), size, val) }}
    else if at >= {SWRAM[0]}u32 {{ store(mut swram, (at - {SWRAM[0]}u32).to_u64(), size, val) }}
    else {{ store(mut wram7, (at - {WRAM7[0]}u32).to_u64(), size, val) }}
}}
""")
    # block transfers: a block lies in one page, so the memory is chosen once
    text = tree.read("block.blood")
    for name, call in (("block_load", "load"), ("block_store", "store")):
        a = text.index(f"fn {name}(")
        a = text.rindex("@overflow", 0, a)
        b = match_close(text, text.index("{", text.index(f"fn {name}("))) + 1
        body = text[a:b]
        mut = "mut " if call == "store" else ""
        ret = "u32"
        head = "mut c: Cpu, m: Mem" if call == "load" else "c: Cpu, mut m: Mem"
        cpu = "mut c" if call == "load" else "c"
        # the inner loop takes its one buffer and no `m`, so that no others follow it
        inner = body.replace(f"fn {name}(", f"fn {name}_in(").replace(head, head.split(",")[0] + f", {mut}buf: [u8]")
        inner = inner.replace("m.ram", "buf")
        assert "buf" in inner
        picks = []
        for lo, hi, buf in ((0, MAIN[1], "mram"), (DTCM[0], DTCM[1], "dtcm"), (ITCM[0], ITCM[1], "itcm"),
                            (SWRAM[0], SWRAM[1], "swram"), (WRAM7[0], WRAM7[1], "wram7")):
            picks.append((lo, hi, f"{name}_in({cpu}, {mut}{buf}, at - {lo}u32, list) + {lo}u32"))
        outer = (f"@overflow(wrap)\n@inline(always)\nfn {name}({head}, at: u32, list: u32) -> {ret} {{\n"
                 f"    if at < {MAIN[1]}u32 {{ return {picks[0][2]} }}\n"
                 + "".join(f"    if at >= {lo}u32 && at < {hi}u32 {{ return {e} }}\n" for lo, hi, e in picks[1:4])
                 + f"    {picks[4][2]}\n}}")
        text = text[:a] + inner + "\n\n" + outer + text[b:]
    text = re.sub(r"(\w+) = std\.bytes\.load_u32_le\(m\.ram, (\w+)\.to_u64\(\)\)", r"\1 = sel_load(m, \2, 4u32)", text)
    text = re.sub(r"let pc: u32 = std\.bytes\.load_u32_le\(m\.ram, (\w+)\.to_u64\(\)\)",
                  r"let pc: u32 = sel_load(m, \1, 4u32)", text)
    text = re.sub(r"std\.bytes\.store_u32_le_slice\(mut m\.ram, (\w+)\.to_u64\(\), ([^\n]+?)\)( \}|\n)",
                  r"sel_store(mut m, \1, 4u32, \2)\3", text)
    assert "m.ram" not in text, [l for l in text.split("\n") if "m.ram" in l]
    tree.write("block.blood", text)


# ---- the entry point ---------------------------------------------------------

ENTRY = """// SPDX-License-Identifier: GPL-3.0-or-later

/// Makes the buffers the core borrows and hands them to the commands. `--map=KIND` after the
/// command chooses what backs them: heap, anon, memfd, cow (a private mapping of a memfd)
/// or huge (anonymous, 2 MiB aligned, `MADV_HUGEPAGE`).
namespace cpu;

shareable extern service Os {
    fn mmap(addr: u64, len: u64, prot: i32, flags: i32, fd: i32, off: i64) -> i64 = "mmap";
    fn memfd_create(name: std.ffi.CStr, flags: u32) -> i32 = "memfd_create";
    fn ftruncate(fd: i32, len: i64) -> i32 = "ftruncate";
    fn madvise(addr: u64, len: u64, advice: i32) -> i32 = "madvise";
}

extern service Addr {
    @c_symbol("core_enter") fn enter() -> std.ffi.CFn<u64>;
}

extern service Call {
    @indirect fn enter(fp: u64, %SIG%) -> u32;
}

@c_fn("core_enter")
fn core_enter(%DECL%) -> u32 {
    provide { std.sys.Host, Perf } {
        dispatch(%ARGS%).to_u32()
    }
}

/// Faults every page in before anything is timed.
fn touch(mut b: [u8]) {
    let at: u64 = 0u64
    while at < b.len() {
        b[at] = 0u8
        at += 4096u64
    }
}

/// The kind a `--map=KIND` argument names; "" for every other argument.
fn map_flag(a: str) -> str {
    if a == "--map=anon" { return "anon" }
    if a == "--map=memfd" { return "memfd" }
    if a == "--map=cow" { return "cow" }
    if a == "--map=huge" { return "huge" }
    if a == "--map=heap" { return "heap" }
    ""
}

fn map_kind(args: [str]) -> str {
    for i in 0u64..args.len() {
        let kind: str = map_flag(args[i].clone())
        if kind != "" { return kind }
    }
    "%DEFAULT%"
}

/// `len` bytes of fresh zeroed memory of the given kind; 0 when the kernel refuses.
fn map(kind: str, len: u64) -> u64 needs { Os } {
    let rw: i32 = 3i32
    let at: i64 = -1i64
    if kind == "anon" {
        at = Os.mmap(0u64, len, rw, 34i32, -1i32, 0i64)          // private, anonymous
    } else if kind == "huge" {
        let big: u64 = 0x20_0000u64
        let raw: i64 = Os.mmap(0u64, len + big, rw, 34i32, -1i32, 0i64)
        if raw > 0i64 {
            let up: u64 = (raw.to_u64() + big - 1u64) & ~(big - 1u64)
            let _ = Os.madvise(up, len, 14i32)                  // MADV_HUGEPAGE
            at = up.to_i64()
        }
    } else {
        let fd: i32 = Os.memfd_create(c"core", 0u32)
        if fd >= 0i32 && Os.ftruncate(fd, len.to_i64()) == 0i32 {
            at = Os.mmap(0u64, len, rw, if kind == "cow" { 2i32 } else { 1i32 }, fd, 0i64)
        }
    }
    if at <= 0i64 { 0u64 } else { at.to_u64() }
}

pub fn main() -> u8 {
    provide { std.Unsafe } {
        provide { std.sys.Host, Perf, Os, Addr, Call } {
            start()
        }
    }
}

fn start() -> u8 needs { std.sys.Host, Perf, Os, Addr, Call, std.Unsafe } {
    let args: Vec<str> = std.os.args()
    let kind: str = map_kind(args.view_of())
%BODY%}
"""

# How each layout makes its buffers. d and b1 are only ever on the heap.
def mapped_body(lens, call):
    lines = []
    for i, n in enumerate(lens):
        lines.append(f"    let p{i}: u64 = map(kind, {u(n)})\n"
                     f"    if p{i} == 0u64 {{ return 9u8 }}\n")
    return "".join(lines) + f"    Call.enter(std.ffi.CFn.raw(Addr.enter()), {call}).to_u8()\n"


def heap_body(lay):
    out = ""
    for n, _, size in lay.params:
        out += (f"        let {n}_buf: Vec<u8> = std.bytes.Bytes.zeroed({u(size)}).into_vec()\n"
                f"        let {n}: [u8] = {n}_buf.view_of_mut()\n"
                f"        touch(mut {n}[0u64..{u(min(size, size if size <= RAM_LEN else size - LOG_CAP))}])\n")
    return out + f"        return dispatch({lay.args(True)})\n"


def entry(tree, lay):
    """Splits `main` into the dispatch, which takes the buffers, and what makes them."""
    text = tree.read("main.blood")
    a = text.index("pub fn main() -> u8 {")
    b = match_close(text, text.index("{", a)) + 1
    body = text[a:b]
    head = "pub fn main() -> u8 {\n    provide { std.sys.Host, Perf } {\n"
    assert body.startswith(head)
    body = body[len(head):].rstrip()
    assert body.endswith("}\n}")
    inner = body[:-len("}\n}")].rstrip() + "\n"
    disp = ("/// The commands.\nfn dispatch() -> u8 needs { std.sys.Env, std.sys.Fs, std.sys.Stdio, Perf } {\n"
            + inner + "}")
    # `dispatch` is threaded by hand: it has no `m`, and only its harness calls take buffers
    disp = disp.replace("fn dispatch()", f"fn dispatch({lay.decl(True)})")
    # `--map` belongs to the entry: the commands count their arguments
    old = "        let args: Vec<str> = std.os.args()\n"
    assert disp.count(old) == 1
    disp = disp.replace(old, "        let all: Vec<str> = std.os.args()\n"
                             "        let args: Vec<str> = Vec.new()\n"
                             "        for i in 0u64..all.len() {\n"
                             "            if map_flag(all[i].clone()) == \"\" { args.push(all[i].clone()) }\n"
                             "        }\n")
    disp = disp.replace(" needs { std.sys.Env, std.sys.Fs, std.sys.Stdio, Perf } {", " needs { std.sys.Env, std.sys.Fs, std.sys.Stdio, Perf }"
                        + lay.requires() + " {", 1)
    tree.write("main.blood", text[:a] + disp + text[b:])


def finish_entry(tree, lay):
    if lay.kind == "e":
        sig = "addr: u64"
        decl, args = "mut ar: Arena", "mut ar"
        body = mapped_body([ARENA_LEN], "p0")
        default = "anon"
        tree.write("arena.blood",
                   "// SPDX-License-Identifier: GPL-3.0-or-later\n\n/// The borrowed buffers as one typed array.\n"
                   f"namespace cpu;\n\n@repr(C)\npub struct Arena {{ b: [u8; {ARENA_LEN}] }}\n")
    else:
        sig = ", ".join(f"a{i}: u64, l{i}: u64" for i in range(len(lay.params)))
        decl, args = lay.decl(True), lay.args(True)
        body = mapped_body([s for _, _, s in lay.params], ", ".join(f"p{i}, {u(s)}" for i, (_, _, s) in enumerate(lay.params)))
        default = "heap"
    if lay.kind == "e":
        text = body
    else:
        text = '    if kind == "heap" {\n' + heap_body(lay) + "    }\n" + body
    src = (ENTRY.replace("%SIG%", sig).replace("%DECL%", decl).replace("%ARGS%", args)
           .replace("%BODY%", text).replace("%DEFAULT%", default))
    if lay.kind == "e":
        src = src.replace("/// Faults every page", "/// Faults every page (unused: the mapping is touched as it is filled).\n///")
    tree.write("entry.blood", src)
    tree.sub("package.blood", '["syscall", "read"]',
             '["syscall", "read", "mmap", "memfd_create", "ftruncate", "madvise", "core_*", "@indirect"]')


SIZES = """
/// `sizes`: the bytes of the structs a console consists of, without its buffers.
fn sizes() -> u8 needs { std.sys.Stdio } fails { std.sys.IoError } {
    std.sys.Stdio.write_out("mem=${std.mem.size_of<Mem>()} cpu=${std.mem.size_of<Cpu>()} runs=${std.mem.size_of<Runs>()}\\n")?
    0u8
}
"""


def sizes(tree):
    tree.sub("main.blood", '        let vectors: bool = args.len() == 2u64',
             '        if args.len() == 1u64 && args[0u64] == "sizes" {\n'
             '            return try { sizes()? } catch { std.sys.IoError { .. } => 1u8 }\n'
             '        }\n'
             '        let vectors: bool = args.len() == 2u64')
    tree.write("main.blood", tree.read("main.blood") + SIZES)


def apply(tree, kind, stated="every"):
    sizes(tree)
    if kind == "a":
        return
    lay = Layout(kind, stated)
    log_and_bios(tree, lay)
    rebuild_loops(tree, lay)
    if kind == "d":
        select_d(tree)
    rewrite_memory(tree, lay)
    entry(tree, lay)
    thread(tree, lay)
    finish_entry(tree, lay)
