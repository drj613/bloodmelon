# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise hookcheck.py same with synthetic replay tables."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


CHECKER = Path(__file__).with_name("hookcheck.py")
CPU = "arm9_r15 arm9_cpsr arm9_regs arm9_bank arm7_r15 arm7_cpsr arm7_regs arm7_bank".split()
RAM = "mainram swram wram7 itcm dtcm".split()
INSNS = "arm9_insns_n arm9_insns arm7_insns_n arm7_insns".split()
ORACLE = ["frame"] + CPU + RAM + INSNS
NDS = "frame lines arm9_ts arm7_ts sys_ts".split() + CPU + RAM + ["vram", "palette", "oam"] + INSNS
REF = (["frame", "nds_frame", "lag"] + NDS[1:-4]
       + "io fb_top fb_bottom audio_n audio audioraw_n audioraw unsaved".split() + INSNS)


def table(columns, count=2, mismatch=None):
    lines = ["# replay", "\t".join(columns)]
    for frame in range(count):
        values = {name: str(100 * index + frame) for index, name in enumerate(REF)}
        if frame == 1 and mismatch:
            values[mismatch] = "9999"
        lines.append("\t".join(values.get(name, "0") for name in columns))
    return "\n".join(lines) + "\n"


class ReplayTest(unittest.TestCase):
    def check_same(self, ref, out, expected):
        with tempfile.TemporaryDirectory() as directory:
            ref_path = Path(directory) / "ref.tsv"
            out_path = Path(directory) / "out.tsv"
            ref_path.write_text(ref)
            out_path.write_text(out)
            result = subprocess.run(
                [sys.executable, "-IB", CHECKER, "same", ref_path, out_path, "2"],
                capture_output=True, text=True)
        self.assertEqual(result.stderr, "")
        self.assertEqual(result.returncode, 0 if expected else 1)

    def test_nds_matches_reference_prefix(self):
        self.assertEqual((len(NDS), len(REF)), (25, 35))
        self.check_same(table(REF, 3), table(NDS), True)

    def test_cpu_replay(self):
        self.check_same(table(ORACLE), table(ORACLE), True)

    def test_value_mismatch_in_second_frame(self):
        for column in ("frame", "arm9_regs", "vram", "arm7_insns"):
            with self.subTest(column=column):
                self.check_same(table(REF), table(NDS, mismatch=column), False)

    def test_incomplete_or_unknown_columns(self):
        for columns in (["frame"], ["frame", "lines"], NDS[1:], NDS + ["unknown"]):
            with self.subTest(columns=columns):
                self.check_same(table(REF), table(columns), False)

    def test_malformed_tables_on_either_side(self):
        for side in ("ref", "out"):
            columns = REF if side == "ref" else NDS
            last = table(columns).rstrip("\n")
            for problem, bad in (
                ("empty file", ""),
                ("missing header", "# replay\n"),
                ("empty name", table(columns + [""])),
                ("duplicate", table(columns + ["arm9_regs"])),
                ("extra field", last + "\textra\n"),
                ("short row", last.rsplit("\t", 1)[0] + "\n"),
            ):
                with self.subTest(side=side, problem=problem):
                    if side == "ref":
                        self.check_same(bad, table(NDS), False)
                    else:
                        self.check_same(table(REF), bad, False)

    def test_frame_count(self):
        for ref_count, out_count in ((1, 2), (2, 1), (3, 3)):
            with self.subTest(ref=ref_count, out=out_count):
                self.check_same(table(REF, ref_count), table(NDS, out_count), False)


if __name__ == "__main__":
    unittest.main()
