# SPDX-License-Identifier: GPL-3.0-or-later
"""A replay must compare all promised columns and the complete requested state."""
import struct
import tempfile
import unittest
from pathlib import Path
from subprocess import CompletedProcess
from unittest.mock import patch

import remap


FIELDS = ("frame lines arm9_ts arm7_ts sys_ts arm9_r15 arm9_cpsr arm9_regs arm9_bank "
          "arm7_r15 arm7_cpsr arm7_regs arm7_bank mainram swram wram7 itcm dtcm vram "
          "palette oam arm9_insns_n arm9_insns arm7_insns_n arm7_insns").split()


def rows(fields, frames=(0, 1)):
    return "\t".join(fields) + "\n" + "".join(
        "\t".join(str(i) if f == "frame" else "1" for f in fields) + "\n" for i in frames)


def state(*sections):
    body = b"".join(struct.pack("<4sI8x", s, 17) + b"x" for s in sections)
    return struct.pack("<4sII4x", b"MELN", 14, len(body) + 16) + body


class Replay(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.out = Path(d.name)
        (self.out / "ref.tsv").write_text(rows(FIELDS + ["fb_top", "fb_bottom"]))

    def run_core(self, text):
        with patch.object(remap, "sh", return_value=CompletedProcess([], 0, text, "")):
            return remap.replay("nds", self.out, "test", self.out)

    def test_reordered_columns(self):
        self.assertIsNone(self.run_core(rows(list(reversed(FIELDS)))))

    def test_truncated_run_even_if_all_remaining_rows_agree(self):
        self.assertIsNotNone(self.run_core(rows(FIELDS, (0,))))
        with patch.object(remap, "build", return_value=self.out / "test.nds"), \
             patch.object(remap, "frames", return_value=3), \
             patch.object(remap, "sh", return_value=CompletedProcess([], 0, "", "")), \
             patch.object(remap, "check_program"):
            with self.assertRaises(remap.Failure):
                remap.record("test", "ref", self.out)

    def test_stream_layout(self):
        stream = self.out / "stream.bin"
        header = struct.pack("<8sIIQ", b"RCSTRM01", remap.RECORD.size, 2, 0)
        row = remap.RECORD.pack(remap.WRITE, 0, 0, 0, 0, 0, 0, 12, 0, 1, 19)
        data = header + b"\n\n" + row
        stream.write_bytes(data)
        self.assertEqual(list(remap.writes(stream)), [(1, 12, 19)])
        for damaged in (b"", b"x" + data[1:], data[:8] + bytes(4) + data[12:],
                        header[:12] + b"\xff" * 4 + header[16:], data[:-1],
                        data + b"\x00", data[:-8] + struct.pack("<II", 2, 19)):
            stream.write_bytes(damaged)
            with self.assertRaises(remap.Failure):
                list(remap.writes(stream))

    def test_replay_needs_each_column_once(self):
        for text in (rows(["frame"]), rows(FIELDS[:-1]), rows(FIELDS + ["oam"]),
                     rows(FIELDS + ["wrong"]), rows(FIELDS, ()), rows(FIELDS, (0, 0)),
                     rows(FIELDS).replace("\n0\t", "\n0\t1\t"), "", "# stopped\n"):
            with self.subTest(text=text[:30]):
                with self.assertRaises(remap.Failure):
                    self.run_core(text)

    def test_missing_and_extra_sections_and_trailing_bytes(self):
        ref, ours = self.out / "ref.state", self.out / "core.state"
        ref.write_bytes(state(b"GPUG", b"GP2A"))
        ours.write_bytes(ref.read_bytes())
        self.assertEqual(remap.differences(ours, ref), [])
        ours.write_bytes(state(b"GPUG"))
        self.assertTrue(remap.differences(ours, ref))
        self.assertEqual(remap.differences(ours, ref, ["GPUG"]), [])
        ours.write_bytes(state(b"GPUG", b"GP2A", b"GP2B"))
        self.assertTrue(remap.differences(ours, ref))
        for data in (ref.read_bytes()[:-1], ref.read_bytes() + b"extra",
                     state(b"GPUG", b"GPUG"), b"", state(b"GPUG")[:20] + bytes(13)):
            ours.write_bytes(data)
            with self.assertRaises(remap.Failure):
                remap.differences(ours, ref)


if __name__ == "__main__":
    unittest.main()
