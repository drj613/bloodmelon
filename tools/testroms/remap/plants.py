#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plants one missed invalidation at a time in a copy of the CPU prototype, rebuilds it,
and lists the programs that catch it. See README.md.

    plants.py --ref REFCORE --proto DIR --work DIR [--jobs N] [NAME...]

DIR for --proto is the generated source of prototypes/cpu-core with layout e and hooks.
It fails when a plant goes unnoticed by the everyday programs of remap.py. Without
names, every plant is built and the fewest programs that catch them all are printed.
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import remap  # noqa: E402


class Edit:
    """Replaces `old` in FILE; it must occur `count` times, so a changed prototype fails loudly."""

    def __init__(self, file, old, new="", count=1):
        self.file, self.old, self.new, self.count = file, old, new, count

    def apply(self, src):
        path = src / self.file
        text = path.read_text()
        if text.count(self.old) != self.count:
            raise SystemExit("plants: %s has %d of %r, expected %d: the prototype changed; update plants.py"
                             % (self.file, text.count(self.old), self.old, self.count))
        path.write_text(text.replace(self.old, self.new))


def keep(file, before, dropped, after="", count=1):
    """Removes `dropped` from between two pieces of text that stay."""
    return Edit(file, before + dropped + after, before + after, count)


FLUSH = "    tlb_flush(mut m, mut ar)\n"
TAG = "        c.tag = if c.user_map { 3u32 } else { 1u32 }\n"
MAP = "        c.user_map = (newmode & 0x1Fu32) == 0x10u32\n"
REPERMIT = "\n            repermission(mut m, mut ar, %s, %du32)"


def repermit(register, diff, bits):
    return keep("cp15.blood", register, REPERMIT % (diff, bits))


# One missed invalidation each, for every derived thing the prototype keeps.
CACHE_PLANTS = {
    "dtcm-flush": [keep("mem.blood", "", FLUSH, "    if (m.control & 0x1_0000u32)")],
    "itcm-flush": [keep("mem.blood", "", FLUSH, "    if (m.control & 0x4_0000u32)")],
    "wram-flush": [keep("mem.blood", "", FLUSH, "    m.wramcnt = val\n")],
    "protection-flush": [keep("mem.blood", "", FLUSH, "    for i in start..end {")],
    "jump-check": [keep("tlb.blood", "pub fn tlb_flush(mut m: Mem, mut ar: Arena) {\n",
                        "    m.exec_ok = 0u32\n")],
    "mode-tlb-key": [keep("core.blood", "", TAG, count=3)],
    "mode-protection-map": [Edit("core.blood", MAP + TAG,
                                 "        c.tag = if (newmode & 0x1Fu32) == 0x10u32 { 3u32 } else { 1u32 }\n",
                                 count=3)],
    "itcm-window": [keep("cp15.blood", "m.itcm_setting = val & 0x3Eu32\n            update_itcm(mut m, mut ar)",
                         "\n            set_window(mut c, m, ar)")],
    "control-window": [keep("cp15.blood", "{ 0xFFFF_0000u32 } else { 0u32 }",
                            "\n            set_window(mut c, m, ar)")],
    "control-cache-bits": [Edit("cp15.blood", "(old & 0x1005u32) != (val & 0x1005u32)",
                                "(old & 1u32) != (val & 1u32)")],
    "data-cacheable": [repermit("m.pu_data_cacheable = val", "diff", 1)],
    "code-cacheable": [repermit("m.pu_code_cacheable = val", "diff", 1)],
    "data-permission": [repermit("m.pu_data_rw = spread(val)", "old ^ m.pu_data_rw", 4),
                        repermit("m.pu_data_rw = val", "diff", 4)],
    "code-permission": [repermit("m.pu_code_rw = spread(val)", "old ^ m.pu_code_rw", 4),
                        repermit("m.pu_code_rw = val", "diff", 4)],
    "region": [keep("cp15.blood", "m.pu_region[((id >> 4u32) & 7u32).to_u64()] = val",
                    "\n            update_pu_regions(mut m, mut ar, true)")],
    "arm7-code-times": [keep("mem.blood", "        ar.b[11730944u64 + (i * 4u64 + 3u64)] = s32.to_u8()\n    }\n",
                             "    set_code7(mut m, mut ar, m.code7_index, m.code7_thumb)\n")],
    "slot-waits": [Edit("bus.blood", "{ set_gba_timings(mut m, mut ar) }", "{ }")],
    "wifi-waits": [keep("bus.blood", "m.wifiwaitcnt = (val & 0xFFFFu64).to_u32()\n",
                        "            update_wifi_timings(mut m, mut ar)\n")],
    "wifi-power": [Edit("bus.blood", "{ update_wifi_timings(mut m, mut ar) }\n        },\n        9u32",
                        "{ }\n        },\n        9u32")],
}

# The prototype has no decoded code yet, so the writers are tested with a stand-in: a second
# copy of the memories code can run from. Fetches read the copy, and every write updates it.
# A writer that does not is a missed invalidation.
ARENA = 96141312
CODE_BYTES = 4325376            # main RAM, shared WRAM, ARM7 WRAM, ITCM
MAIN, WRAM7, SWRAM, ITCM = (0, 4194304), (4194304, 4259840), (4259840, 4292608), (4292608, 4325376)

STORE = re.compile(r"^( *)store\(mut ar\.b\[(\d+)u64\.\.\d+u64\], (.+), (size|4u32), val\)$", re.M)
WRITERS = {
    "arm9": [("bus.blood", r"fn bus9_write\(|fn data_write_slow\w*\(|fn write32s_slow\w*\(")],
    "arm7": [("bus.blood", r"fn bus7_write\(")],
    "dma": [("bus.blood", r"pub fn ram_write\(")],
}


def touch_writes(src, file, functions, dropped):
    """After each store to RAM in the named functions, update the copy (unless `dropped`)."""
    path = src / file
    text = path.read_text()
    found = 0
    heads = list(re.finditer(r"^(?:%s)" % functions.replace("|", "|^"), text, re.M))
    for head in reversed(heads):    # from the end, so that earlier positions stay right
        end = text.index("\n}\n", head.start())
        body = text[head.start():end]

        def mirrored(s):
            if int(s[2]) >= CODE_BYTES:     # the DTCM holds no code
                return s[0]
            return "%s\n%scode_touch(mut ar, %su64 + %s, %s)" % (s[0], s[1], s[2], s[3], s[4])

        new, n = STORE.subn(mirrored, body)
        found += n
        if not dropped:
            text = text[:head.start()] + new + text[end:]
    if not found:
        raise SystemExit("plants: no RAM store found in %s for %s; update plants.py" % (file, functions))
    path.write_text(text)


def shadow(at):
    return "ar.b[%du64..%du64]" % (ARENA + at[0], ARENA + at[1])


def stand_in(src, dropped=None):
    """Adds the copy of code memory to the source in `src`."""
    Edit("arena.blood", "[u8; %d]" % ARENA, "[u8; %d]" % (ARENA + CODE_BYTES)).apply(src)
    Edit("entry.blood", "map(kind, %du64)" % ARENA, "map(kind, %du64)" % (ARENA + CODE_BYTES)).apply(src)
    # every write takes the slow path, which the writers below cover
    Edit("tlb.blood", "addr: u32, write: bool) {\n    let page: u32",
         "addr: u32, write: bool) {\n    if write { return }\n    let page: u32", count=2).apply(src)

    for cpu, sites in WRITERS.items():
        for file, functions in sites:
            touch_writes(src, file, functions, cpu == dropped)

    core = src / "core.blood"
    text = core.read_text()
    for load in ("load_u32_le", "load_u16_le"):
        for at in (MAIN, WRAM7, SWRAM, ITCM):
            text = text.replace("%s(ar.b[%du64..%du64]" % (load, *at), "%s(%s" % (load, shadow(at)))
    for width, load in ((32, "load_u32_le"), (16, "load_u16_le")):
        call = "    bus7_read%d(mut c, mut m, mut ar, addr)\n}" % width
        if text.count(call) != 1:
            raise SystemExit("plants: fetch7_%d changed; update plants.py" % width)
        mask = "~%du32" % (width // 8 - 1)
        swram = "std.bytes.%s(%s, m.sw7_base + (addr & m.sw7_mask & %s).to_u64())" % (load, shadow(SWRAM), mask)
        wram7 = "std.bytes.%s(%s, (addr & 0xFFFFu32 & %s).to_u64())" % (load, shadow(WRAM7), mask)
        if width == 16:
            swram, wram7 = swram + ".to_u32()", wram7 + ".to_u32()"
        text = text.replace(call, """    if (addr >> 24u32) == 3u32 {
        if (addr & 0x0080_0000u32) == 0u32 && m.sw7_on { return %s }
        return %s
    }
%s""" % (swram, wram7, call))
    core.write_text(text)

    with (src / "bus.blood").open("a") as f:
        f.write("""
/// Brings the copy of code memory up to date after a write at `at`.
@overflow(wrap)
fn code_touch(mut ar: Arena, at: u64, size: u32) {
    for i in 0u64..size.to_u64() { ar.b[%du64 + at + i] = ar.b[at + i] }
}
""" % ARENA)
    # the copy starts as the state loaded it
    Edit("main.blood", "    m.log_pos = 40u64\n    m.log_check",
         "    for i in 0u64..%du64 { ar.b[%du64 + i] = ar.b[i] }\n    m.log_pos = 40u64\n    m.log_check"
         % (CODE_BYTES, ARENA)).apply(src)


PLANTS = list(CACHE_PLANTS) + ["code-" + cpu for cpu in WRITERS]
# builds that must pass every program
CONTROLS = ["clean", "stand-in"]


def build(name, proto, work, blood):
    src = work / "build" / name
    shutil.rmtree(src, ignore_errors=True)
    shutil.copytree(proto, src)
    if name == "stand-in":
        stand_in(src)
    elif name.startswith("code-") and name[5:] in WRITERS:
        stand_in(src, name[5:])
    elif name != "clean":
        for edit in CACHE_PLANTS[name]:
            edit.apply(src)
    out = work / "bin" / name
    out.parent.mkdir(exist_ok=True)
    r = remap.sh([blood, "build", "--release", "--lto", "thin", "-o", str(out), "."], cwd=src,
                 env=dict(os.environ, BLOOD_QUERY_V2_COLD="1", BLOOD_JOBS="2"))
    if r.returncode:
        raise SystemExit("plants: %s does not build:\n%s" % (name, (r.stdout + r.stderr)[-3000:]))
    return out


def fewest(catches):
    """The smallest set of programs holding one of each plant's catchers."""
    best = None

    def search(chosen, left):
        nonlocal best
        if best is not None and len(chosen) + bool(left) >= len(best):
            return
        if not left:
            best = chosen
            return
        hardest = min(left, key=lambda plant: len(catches[plant]))
        for program in sorted(catches[hardest]):
            search(chosen + [program], [p for p in left if program not in catches[p]])

    search([], list(catches))
    return sorted(best)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--ref", required=True, help="refcore built with REFCORE_HOOKS=ON")
    p.add_argument("--proto", required=True, type=Path, help="generated prototype source")
    p.add_argument("--work", required=True, type=Path)
    p.add_argument("--blood", default="blood")
    p.add_argument("--jobs", type=int, default=2)
    p.add_argument("names", nargs="*", help="of %s" % ", ".join(CONTROLS + PLANTS))
    args = p.parse_args()
    unknown = set(args.names) - set(CONTROLS + PLANTS)
    if unknown:
        p.error("no plant called %s" % ", ".join(sorted(unknown)))
    work = args.work.resolve()
    ref = str(Path(shutil.which(args.ref)).resolve())
    programs = remap.cases() + ["gen-%d" % s for s in remap.SEEDS]
    expected = remap.known()
    bios = remap.zero_bios(work)

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        list(pool.map(lambda n: remap.record(n, ref, work / "programs" / n), programs))

        def fails(core, name):
            found = remap.replay(str(core), work / "programs" / name, bios)
            if name in expected:
                return not (found and found.startswith(expected[name]))
            return found is not None

        catches, bad = {}, []
        for plant in args.names or CONTROLS + PLANTS:
            core = build(plant, args.proto.resolve(), work, args.blood)
            caught = [n for n, hit in zip(programs, pool.map(lambda n: fails(core, n), programs)) if hit]
            if plant in CONTROLS:
                if caught:
                    bad.append(plant)
                print("%-20s %s" % (plant, "fails %s" % " ".join(caught) if caught else "passes all"), flush=True)
            else:
                catches[plant] = set(caught)
                if not caught:
                    bad.append(plant)
                hand = [n for n in caught if not n.startswith("gen-")]
                print("%-20s %2d programs: %s + %d generated" % (plant, len(caught), " ".join(hand) or "-",
                                                             len(caught) - len(hand)), flush=True)

    for plant, caught in catches.items():
        everyday = [n for n in remap.EVERYDAY if n in caught]
        print("%-20s everyday: %s" % (plant, " ".join(everyday) or "none"))
        if caught and not everyday:
            bad.append(plant)
    if bad:
        print("FAILED: %s" % " ".join(bad))
        return 1
    if not args.names:
        print("fewest programs that catch all %d plants: %s" % (len(PLANTS), " ".join(fewest(catches))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
