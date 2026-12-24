# SPDX-License-Identifier: GPL-3.0-or-later
"""Adds execute hooks (hooks.blood) to a generated copy of ../cpu-tight's line A, before the
layout is changed, so they work on any layout.

The interpreter loops stay as they are. Each gets a copy, `execute9h` and `execute7h`, that
tests the next instruction's address against a byte map; `run_slice` picks the copy only
while a hook exists.

The `hooksmc` command is `smc` with hooks on the program's own code, resumed at every stop.
With `oracle`, it also counts the instructions that ran at a hooked address.
The `replay` and `bench` commands take `--hooks FILE` (lines `x CPU HEXADDR`),
`--print-hits` and `--churn SEED` (add and remove hooks while stopped).

Also adds rederive.blood, with `--rederive N` (rebuild all derived state after about one
slice in N) and, then, a count of the mapping changes the run made.
"""
import os
import re
import shutil

HERE = os.path.dirname(os.path.abspath(__file__))

FIELDS = """    // execute hooks (hooks.blood)
    stopped: u32 = 0,
    stop_pc: u32 = 0,
    stop_ran: bool = false,
    skip_pc: u32 = 0,           // the stop being resumed, and `count` when it was made
    skip_count: u64 = 0xFFFF_FFFF_FFFF_FFFF,
    hits: u64 = 0,              // the harness's
    skipped: u64 = 0,
    print_hits: bool = false,
    churn: u64 = 0,             // nonzero: change the hooks at every stop, seeded by this
    hook_n: u32 = 0,
    hook_at: [u32; 128] = [0u32; 128],      // sorted
    hook_map: [u8; 4096] = [0u8; 4096],     // built from hook_at
}
"""

SMC = """
/// The first 128 halfwords of the program.
fn hook_code(mut c: Cpu, entry: u32) {
    for k in 0u32..MAX_HOOKS { let _ = add_hook(mut c, (entry & ~1u32) + k * 2u32) }
}

/// A slice, resumed at every stop; every third time the hook is taken out and put back.
fn drive(mut c: Cpu, mut m: Mem) {
    loop {
        match run_slice(mut c, mut m) {
            Stop.Hook { pc, ran } => {
                c.hits += 1u64
                if c.hits % 3u64 == 0u64 {
                    remove_hook(mut c, pc)
                    let _ = add_hook(mut c, pc)
                }
            },
            Stop.Slice => break,
        }
    }
}
"""

def rederive(tree):
    """rederive.blood, its counters and its option."""
    shutil.copy(os.path.join(HERE, "rederive.blood"), os.path.join(tree.root, "rederive.blood"))
    text = tree.read("mem.blood")
    a = text.index("pub struct Mem {")
    b = text.index("\n}\n", a)
    tree.write("mem.blood", text[:b + 1]
               + "\n    // rederive.blood\n    rederive_every: u64 = 0,\n    rederive_rng: u64 = 1,\n    rederived: u64 = 0,\n"
               + "    changes_dtcm: u64 = 0,\n    changes_itcm: u64 = 0,\n    changes_pu: u64 = 0,\n    changes_wram: u64 = 0,\n"
               + text[b + 1:])
    # (the first lines stay as they are, so that the plants that change them still apply)
    tree.sub("mem.blood", "pub fn update_dtcm(mut m: Mem) {\n",
             "pub fn update_dtcm(mut m: Mem) {\n    let base: u32 = m.dtcm_base\n    let mask_: u32 = m.dtcm_mask\n")
    tree.sub("mem.blood", "        m.dtcm_mask = 0u32\n    }\n}",
             "        m.dtcm_mask = 0u32\n    }\n"
             "    if base != m.dtcm_base || mask_ != m.dtcm_mask { m.changes_dtcm += 1u64 }\n}")
    tree.sub("mem.blood", "pub fn update_itcm(mut m: Mem) {\n",
             "pub fn update_itcm(mut m: Mem) {\n    let size_: u32 = m.itcm_size\n")
    tree.sub("mem.blood", "        m.itcm_size = 0u32\n    }\n}",
             "        m.itcm_size = 0u32\n    }\n"
             "    if size_ != m.itcm_size { m.changes_itcm += 1u64 }\n}")
    tree.sub("mem.blood", "    if val == m.wramcnt { return }\n", "    if val == m.wramcnt { return }\n    m.changes_wram += 1u64\n")
    tree.sub("pudiff.blood", "        if m.runs.val[i.to_u64()] != v {\n",
             "        if m.runs.val[i.to_u64()] != v {\n            m.changes_pu += 1u64\n")
    tree.sub("replay.blood", "        if m.fail != 0u32 { return false }\n",
             "        maybe_rederive(mut c9, mut c7, mut m)\n        if m.fail != 0u32 { return false }\n")


HARNESS = """
/// `--hooks FILE`: one `x CPU HEXADDR` a line.
fn load_hooks(args: [str], mut c9: Cpu, mut c7: Cpu, mut m: Mem) -> bool needs { std.sys.Fs, std.sys.Stdio } fails { std.sys.IoError } {
    for i in 5u64..args.len() {
        if args[i] == "--rederive" && i + 1u64 < args.len() { m.rederive_every = std.num.parse_u64(args[i + 1u64]) ?? 1u64 }
    }
    m.changes_dtcm = 0u64
    m.changes_itcm = 0u64
    m.changes_pu = 0u64
    m.changes_wram = 0u64
    c9.print_hits = has_flag(args, "--print-hits")
    c7.print_hits = c9.print_hits
    for i in 5u64..args.len() {
        if args[i] == "--churn" && i + 1u64 < args.len() {
            c9.churn = std.num.parse_u64(args[i + 1u64]) ?? 1u64
            c7.churn = c9.churn + 1u64
        }
    }
    for i in 5u64..args.len() {
        if args[i] != "--hooks" || i + 1u64 >= args.len() { continue }
        let path: str = args[i + 1u64]
        let raw: Vec<u8> = std.sys.Fs.read(path)?
        let fields: u64 = 0u64
        let cpu: u32 = 0u32
        let addr: u32 = 0u32
        let digits: u32 = 0u32
        for k in 0u64..raw.len() + 1u64 {
            let b: u8 = if k < raw.len() { raw[k] } else { 10u8 }
            let d: u32 = if b >= 48u8 && b <= 57u8 { b.to_u32() - 48u32 }
                else if b >= 65u8 && b <= 70u8 { b.to_u32() - 55u32 }
                else if b >= 97u8 && b <= 102u8 { b.to_u32() - 87u32 }
                else { 16u32 }
            if d < 16u32 {
                addr = (addr << 4u32) | d
                digits += 1u32
            } else if digits != 0u32 {
                if fields == 0u64 { cpu = addr }
                if fields == 1u64 {
                    let ok: bool = if cpu == 9u32 { add_hook(mut c9, addr) } else { add_hook(mut c7, addr) }
                    if !ok {
                        std.sys.Stdio.eprintln("cpu: $path has more hooks than fit")
                        return false
                    }
                }
                fields += 1u64
                addr = 0u32
                digits = 0u32
            }
            if b == 10u8 { fields = 0u64 }
        }
    }
    true
}

/// What the harness does at a stop: counts it, and prints the state if asked.
@cold
fn on_stop(mut c: Cpu, pc: u32, ran: bool) needs { std.sys.Stdio } {
    c.hits += 1u64
    if !ran { c.skipped += 1u64 }
    if c.print_hits { print_hit(c, pc, ran) }
    if c.churn != 0u64 { churn(mut c, pc) }
}

/// One change while stopped, printed so that hookcheck.py can follow the list.
@cold
@overflow(wrap)
fn churn(mut c: Cpu, pc: u32) needs { std.sys.Stdio } {
    c.churn = c.churn * 6364136223846793005u64 + 1442695040888963407u64
    let r: u32 = (c.churn >> 32u32).to_u32()
    let size: u32 = if (c.cpsr & FLAG_T) != 0u32 { 2u32 } else { 4u32 }
    let cpu: u32 = if c.num == 0u32 { 9u32 } else { 7u32 }
    let step: u32 = size * (1u32 + ((r >> 2u32) & 3u32))
    let kind: u32 = r & 3u32
    // the hook being resumed, one just ahead (often already fetched), one anywhere, one behind
    let at: u32 = if kind == 0u32 { pc }
        else if kind == 1u32 { pc + step }
        else if kind == 3u32 { pc - step }
        else if c.hook_n != 0u32 { c.hook_at[((r >> 8u32) % c.hook_n).to_u64()] }
        else { pc }
    if kind == 0u32 || kind == 2u32 {
        remove_hook(mut c, at)
        std.sys.Stdio.eprintln("C - $cpu $at")
    } else if add_hook(mut c, at) {
        std.sys.Stdio.eprintln("C + $cpu $at")
    }
}

@cold
fn print_hit(c: Cpu, pc: u32, ran: bool) needs { std.sys.Stdio } {
    let thumb: bool = (c.cpsr & FLAG_T) != 0u32
    let size: u32 = if thumb { 2u32 } else { 4u32 }
    let cpu: u32 = if c.num == 0u32 { 9u32 } else { 7u32 }
    let op: u32 = if thumb { c.next0 & 0xFFFFu32 } else { c.next0 }
    let yes: u32 = if ran { 1u32 } else { 0u32 }
    let r15: u32 = c.r[15u64].wrapping_add(size)
    std.sys.Stdio.eprintln("H $cpu ${c.count} ${c.ts} $pc $op ${c.r[0u64]} ${c.r[1u64]} ${c.r[2u64]} ${c.r[3u64]} ${c.r[4u64]} ${c.r[5u64]} ${c.r[6u64]} ${c.r[7u64]} ${c.r[8u64]} ${c.r[9u64]} ${c.r[10u64]} ${c.r[11u64]} ${c.r[12u64]} ${c.r[13u64]} ${c.r[14u64]} $r15 ${c.cpsr} $yes")
}
"""


def hooked_loop(body, name):
    """`body`, the text of a plain loop, as `NAMEh`: the address test before each instruction."""
    def once(old, new):
        assert body.count(old) == 1, (name, old)
        return body.replace(old, new)
    body = once(f"pub fn {name}(", f"pub fn {name}h(")
    body = once("        if (c.halted | c.irq) != 0u32 { kick(mut c) }\n",
                "        // a kick made here is undone if a hook stops before anything runs, so that\n"
                "        // it is made again on the way back in\n"
                "        let own: bool = !c.kicked && (c.halted | c.irq) != 0u32\n"
                "        if (c.halted | c.irq) != 0u32 { kick(mut c) }\n")
    for reg, size in (("2u32", 2), ("4u32", 4)):
        old = f"            c.r[15u64] += {reg}\n"
        body = once(old, f"            let pc{size}: u32 = c.r[15u64] - {reg}\n"
                         f"            if c.hook_map[hook_slot(pc{size})] != 0u8 && hook_check(mut c, pc{size}) {{\n"
                         "                if own {\n"
                         "                    c.kicked = false\n"
                         "                    c.target = c.saved\n"
                         "                }\n"
                         "                return\n"
                         "            }\n" + old)
    return body


def count_ran(tree):
    """A second count of the hits, taken where each instruction that runs is recorded for the
    trace hash, by searching the list: `hooksmc` then prints the stops and this, per CPU."""
    tree.sub("core.blood", "    hook_n: u32 = 0,\n", "    hook_n: u32 = 0,\n    ran_hooked: u64 = 0,\n")
    for name in ("record__9", "record__7"):
        head = f"pub fn {name}(mut c: Cpu, pc: u32, opcode: u32, thumb: u32) {{\n"
        tree.sub("hash.blood", head,
                 head + "    for i in 0u32..c.hook_n { if c.hook_at[i.to_u64()] == pc { c.ran_hooked += 1u64 } }\n")
    tree.sub("smc.blood", 'eprintln("hits ${c9.hits + c7.hits}")',
             'eprintln("hits ${c9.hits} ${c7.hits} ran ${c9.ran_hooked} ${c7.ran_hooked}")')


def apply(tree, oracle=False):
    shutil.copy(os.path.join(HERE, "hooks.blood"), os.path.join(tree.root, "hooks.blood"))
    rederive(tree)

    text = tree.read("core.blood")
    a = text.index("pub struct Cpu {")
    b = text.index("\n}\n", a)
    text = text[:b + 1] + FIELDS + text[b + 3:]
    for name in ("execute9", "execute7"):
        a = text.index(f"pub fn {name}(")
        b = text.index("\n}\n", a) + 3
        start = text.rfind("\n\n", 0, a) + 2           # its comment and attributes too
        copy = hooked_loop(text[start:b], name)
        text = text[:b] + "\n" + copy + text[b:]
    tree.write("core.blood", text)

    # ---- the harness
    tree.sub("replay.blood", "fn run_turn(mut c: Cpu, mut m: Mem) {", "fn run_turn(mut c: Cpu, mut m: Mem) needs { std.sys.Stdio } {")
    tree.sub("replay.blood", "    if c.num == 0u32 { execute9(mut c, mut m) } else { execute7(mut c, mut m) }\n",
             "    loop {\n"
             "        match run_slice(mut c, mut m) {\n"
             "            Stop.Hook { pc, ran } => on_stop(mut c, pc, ran),\n"
             "            Stop.Slice => break,\n"
             "        }\n"
             "    }\n")
    tree.sub("replay.blood", "pub fn run_frame(mut c9: Cpu, mut c7: Cpu, mut m: Mem, frame: u64) -> bool {",
             "pub fn run_frame(mut c9: Cpu, mut c7: Cpu, mut m: Mem, frame: u64) -> bool needs { std.sys.Stdio } {")
    tree.sub("main.blood", "    if !(setup(args, mut c9, mut c7, mut m)?) { return 1u8 }\n",
             "    if !(setup(args, mut c9, mut c7, mut m)?) { return 1u8 }\n"
             "    if !(load_hooks(args, mut c9, mut c7, mut m)?) { return 1u8 }\n", 2)
    tree.sub("main.blood", "    std.sys.Stdio.write_out(out.view_of())?\n",
             "    std.sys.Stdio.write_out(out.view_of())?\n"
             "    if m.rederive_every != 0u64 {\n"
             "        std.sys.Stdio.eprintln(\"rederived=${m.rederived} dtcm=${m.changes_dtcm} itcm=${m.changes_itcm} pu=${m.changes_pu} swram=${m.changes_wram}\")\n"
             "    }\n")
    tree.sub("main.blood", "brmiss=${b1 - b0} ", "brmiss=${b1 - b0} hits=${c9.hits + c7.hits} skipped=${c9.skipped + c7.skipped} ")
    tree.write("main.blood", tree.read("main.blood") + HARNESS)

    # ---- self-modifying programs under hooks
    tree.sub("smc.blood", "pub fn run_smc(path: str) -> u8", "pub fn run_smc(path: str, hooked: bool) -> u8")
    tree.sub("smc.blood", "    smc_start(d, SMC_STATE7, mut c7, mut m)\n",
             "    smc_start(d, SMC_STATE7, mut c7, mut m)\n"
             "    if hooked {\n"
             "        hook_code(mut c9, word(d, SMC_STATE9 + 60u64))\n"
             "        hook_code(mut c7, word(d, SMC_STATE7 + 60u64))\n"
             "    }\n")
    tree.sub("smc.blood", "        execute9(mut c9, mut m)\n", "        drive(mut c9, mut m)\n")
    tree.sub("smc.blood", "        execute7(mut c7, mut m)\n", "        drive(mut c7, mut m)\n")
    tree.sub("smc.blood", "    std.sys.Stdio.write_out(out.view_of())?\n",
             "    std.sys.Stdio.write_out(out.view_of())?\n"
             "    if hooked { std.sys.Stdio.eprintln(\"hits ${c9.hits + c7.hits}\") }\n")
    tree.write("smc.blood", tree.read("smc.blood") + SMC)
    tree.sub("main.blood", '(args[0u64] == "vectors" || args[0u64] == "smc")',
             '(args[0u64] == "vectors" || args[0u64] == "smc" || args[0u64] == "hooksmc")')
    tree.sub("main.blood", 'if args[0u64] == "smc" { run_smc(args[1u64])? }',
             'if args[0u64] == "smc" || args[0u64] == "hooksmc" { run_smc(args[1u64], args[0u64] == "hooksmc")? }')
    if oracle:
        count_ran(tree)
