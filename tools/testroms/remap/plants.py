#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plants one missed invalidation at a time in a copy of core/, rebuilds core/nds,
and lists the programs that catch it. See README.md.

    plants.py --ref REFCORE --work DIR [--jobs N] [NAME...]

It fails when a plant goes unnoticed by the everyday programs of remap.py. Without
names, every plant is built and the fewest programs that catch them all are printed.
"""
import argparse
import concurrent.futures
import os
import shutil
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import remap  # noqa: E402

CORE = Path(__file__).resolve().parents[3] / "core"


class Edit:
    """Replaces `old` in FILE; it must occur `count` times, so a changed core fails loudly."""

    def __init__(self, file, old, new="", count=1):
        self.file, self.old, self.new, self.count = file, old, new, count

    def apply(self, src):
        path = src / self.file
        text = path.read_text()
        if text.count(self.old) != self.count:
            raise SystemExit("plants: %s has %d of %r, expected %d: the core changed; update plants.py"
                             % (self.file, text.count(self.old), self.old, self.count))
        path.write_text(text.replace(self.old, self.new))


def keep(file, before, dropped, after="", count=1):
    """Removes `dropped` from between two pieces of text that stay."""
    return Edit(file, before + dropped + after, before + after, count)


FLUSH = "    tlb_flush(mut sys)\n"
PERMISSION = "\n            repermission(mut sys, mut ar, %s, %du32)"


def no_repaint(register, diff, bits):
    return keep("cp15.blood", register, PERMISSION % (diff, bits))


# One missed invalidation each, for every derived thing the core keeps.
PLANTS = {
    "dtcm-flush": [keep("cp15.blood", "", FLUSH, "    if (sys.guest.cp15.control & 0x1_0000u32)")],
    "itcm-flush": [keep("cp15.blood", "", FLUSH, "    if (sys.guest.cp15.control & 0x4_0000u32)")],
    "wram-flush": [keep("bus.blood", "", FLUSH, "    sys.guest.wramcnt = val\n")],
    "protection-flush": [keep("timing.blood", "", FLUSH, "    for i in start..end {")],
    "jump-check": [keep("tlb.blood", "pub fn tlb_flush(mut sys: Sys) {\n", "    sys.derived.exec_ok = 0u32\n")],
    "mode-tlb-key": [keep("cpu.blood", "    c.user_map = user\n", "    c.tag = if user { 3u32 } else { 1u32 }\n")],
    "mode-protection-map": [keep("cpu.blood", "", "    c.user_map = user\n", "    c.tag = if user")],
    "itcm-window": [keep("cp15.blood", "itcm_setting = val & 0x3Eu32\n            update_itcm(mut sys)",
                         "\n            set_window(mut c, sys)")],
    "control-window": [keep("cp15.blood", "{ 0xFFFF_0000u32 } else { 0u32 }",
                            "\n            set_window(mut c, sys)")],
    "control-cache-bits": [Edit("cp15.blood", "(old & 0x1005u32) != (val & 0x1005u32)",
                                "(old & 1u32) != (val & 1u32)")],
    "data-cacheable": [no_repaint("pu_data_cacheable = val", "diff", 1)],
    "code-cacheable": [no_repaint("pu_code_cacheable = val", "diff", 1)],
    "data-permission": [no_repaint("pu_data_rw = spread(val)", "old ^ sys.guest.cp15.pu_data_rw", 4),
                        no_repaint("pu_data_rw = val", "diff", 4)],
    "code-permission": [no_repaint("pu_code_rw = spread(val)", "old ^ sys.guest.cp15.pu_code_rw", 4),
                        no_repaint("pu_code_rw = val", "diff", 4)],
    "region": [keep("cp15.blood", "pu_region[((id >> 4u32) & 7u32).to_u64()] = val",
                    "\n            update_pu_regions(mut sys, mut ar, true)")],
    "arm7-code-times": [keep("timing.blood", "", "    set_code7(mut sys, ar, sys.guest.code7_index, sys.guest.code7_thumb)\n")],
    "slot-waits": [Edit(f, "{ set_gba_timings(mut sys, mut ar) }", "{ }") for f in ("io7.blood", "io9.blood")],
    "wifi-waits": [keep("io7.blood", "sys.guest.wifiwaitcnt = val\n", "    update_wifi_timings(mut sys, mut ar)\n")],
    "wifi-power": [Edit("io7.blood", "{ update_wifi_timings(mut sys, mut ar) }", "{ }")],
}
# the source as it is must pass every program
CLEAN = "clean"


def build(name, edits, source, work, blood):
    src = work / "build" / name
    shutil.rmtree(src, ignore_errors=True)
    shutil.copytree(source, src, ignore=shutil.ignore_patterns(".blood"))
    for edit in edits:
        edit.apply(src / "nds")
    out = work / "bin" / name
    out.parent.mkdir(exist_ok=True)
    r = remap.sh([blood, "build", "--release", "--lto", "thin", "-o", str(out), "."], cwd=src / "nds",
                 env=dict(os.environ, BLOOD_JOBS="2"))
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


def main(plants=PLANTS, suite=remap.HERE, description=__doc__, record=remap.record, replay=remap.replay):
    """`suite` is a directory with cases/; its own plants come from its plants.py, and so do
    `record` and `replay` if it has a check of its own."""
    p = argparse.ArgumentParser(description=description, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--ref", required=True, help="refcore built with REFCORE_HOOKS=ON")
    p.add_argument("--source", type=Path, default=CORE, help="default: core")
    p.add_argument("--work", required=True, type=Path)
    p.add_argument("--blood", default="blood")
    p.add_argument("--jobs", type=int, default=2)
    p.add_argument("names", nargs="*", help="of %s" % ", ".join([CLEAN, *plants]))
    args = p.parse_args()
    unknown = set(args.names) - {CLEAN, *plants}
    if unknown:
        p.error("no plant called %s" % ", ".join(sorted(unknown)))
    work = args.work.resolve()
    ref = str(Path(shutil.which(args.ref)).resolve())
    programs = remap.cases(suite)
    if suite == remap.HERE:
        programs += ["gen-%d" % s for s in remap.SEEDS]
    everyday_suite = remap.EVERYDAY if suite == remap.HERE else programs
    expected = remap.known(suite)
    bios = remap.zero_bios(work)

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        list(pool.map(lambda n: record(n, ref, work / "programs" / n, suite), programs))

        def fails(core, name):
            found = replay(str(core), work / "programs" / name, name, bios)
            if name in expected:
                return not (found and found.startswith(expected[name]))
            return found is not None

        catches, bad = {}, []
        for plant in args.names or [CLEAN, *plants]:
            core = build(plant, plants.get(plant, []), args.source.resolve(), work, args.blood)
            caught = [n for n, hit in zip(programs, pool.map(lambda n: fails(core, n), programs)) if hit]
            if plant == CLEAN:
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
        everyday = [n for n in everyday_suite if n in caught]
        print("%-20s everyday: %s" % (plant, " ".join(everyday) or "none"))
        if caught and not everyday:
            bad.append(plant)
    if bad:
        print("FAILED: %s" % " ".join(bad))
        return 1
    if not args.names:
        print("fewest programs that catch all %d plants: %s" % (len(plants), " ".join(fewest(catches))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
