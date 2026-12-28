# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests of the built program: sessions, points, batches, recordings and MCP.

They need no game. The ROM is two short programs made here, and the BIOS files are zeros.

    blood build --release --lto thin -o bloodmelon .
    python3 -B test_program.py

BLOODMELON_BIN names another program to test.
BLOODMELON_REFCORE enables a two-frame check against the hooks build of refcore.
"""

import fcntl
import hashlib
import itertools
import json
import os
import pathlib
import re
import resource
import select
import shutil
import signal
import socket
import struct
import subprocess
import tempfile
import time
import unittest
import zlib

PROGRAM = os.path.abspath(os.environ.get(
    "BLOODMELON_BIN", os.path.join(os.path.dirname(__file__), "bloodmelon")))

# ARM9: counts in 0x02000000 and copies the keys to 0x02000004.
ARM9 = [0xE59F1024, 0xE59F3024, 0xE1C130B0, 0xE3A00402, 0xE59F201C, 0xE5901000, 0xE2811001,
        0xE5801000, 0xE1D230B0, 0xE5803004, 0xEAFFFFF9, 0x04000304, 0x00008203, 0x04000130]
# ARM7: copies the pen and X/Y keys to 0x02000008, and reads 8 bytes of the firmware
# flash from address 8 into 0x02000200, again and again.
ARM7 = [0xE59F007C, 0xE59F607C, 0xE59F707C, 0xE1D710B0, 0xE59F2078, 0xE5821000, 0xE3A04C89,
        0xE1C040B0, 0xE3A01003, 0xEB000010, 0xE3A01000, 0xEB00000E, 0xE3A01000, 0xEB00000C,
        0xE3A01008, 0xEB00000A, 0xE3A05000, 0xE3550007, 0x03A04C81, 0x01C040B0, 0xE3A01000,
        0xEB000004, 0xE7C62005, 0xE2855001, 0xE3550008, 0xBAFFFFF6, 0xEAFFFFE7, 0xE1C010B2,
        0xE1D030B0, 0xE3130080, 0x1AFFFFFC, 0xE1D020B2, 0xE12FFF1E, 0x040001C0, 0x02000200,
        0x04000136, 0x02000008]
# ARM9: at line 192 of every frame, counts and makes the count the top screen's backdrop.
COLOUR9 = [0xE59F003C, 0xE59F103C, 0xE1C010B0, 0xE3A02301, 0xE3A01801, 0xE5821000, 0xE3A03405,
           0xE3A04000, 0xE1D250B6, 0xE35500C0, 0x1AFFFFFC, 0xE2844001, 0xE1C340B0, 0xE1D250B6,
           0xE35500C0, 0x0AFFFFFC, 0xEAFFFFF6, 0x04000304, 0x00008203]
# ARM7: with the speakers on, raises SOUNDBIAS by one at line 192 of every frame.
LEVEL7 = [0xE59F0034, 0xE3A01001, 0xE1C010B0, 0xE59F202C, 0xE3A03C02, 0xE3A04301, 0xE1D450B6,
          0xE35500C0, 0x1AFFFFFC, 0xE2833001, 0xE1C230B0, 0xE1D450B6, 0xE35500C0, 0x0AFFFFFC,
          0xEAFFFFF6, 0x04000304, 0x04000504]
# "MELN", bytes 8 to 11 of the firmware melonDS generates
FIRMWARE_WORD = 0x4E4C454D
COUNT = "0x02000000@u32"
KEYS = "0x02000004@u32"
PEN = "0x02000008@u32"
FIRMWARE = "0x02000200@u32"
# frames of a run that lasts until something stops it
LONG = 100000
NOP = 0xE1A00000


def branch(at, to):
    return 0xEA000000 | ((to - at - 8) >> 2 & 0xFFFFFF)


def code(at, words):
    """Pokes that put `words` at `at` before the first frame."""
    return [{"at": 0, "addr": f"0x{at + 4 * i:08X}@u32", "value": w} for i, w in enumerate(words)]


# ARM9's loop starts at 0x02000814, reads the keys at 0x02000820 and branches back at
# 0x02000828. ARM7's loop branches back at 0x02380068.
NO_KEY_READS = code(0x02000820, [NOP])
# 21 more stores to the counter, so that it has 22 writers
MANY_WRITERS = code(0x02100000, [0xE5801000] * 21 + [branch(0x02100054, 0x02000814)]) + \
    code(0x02000828, [branch(0x02000828, 0x02100000)])
# the ARM7 asks for GBA mode through HALTCNT, which ends a run inside a frame
GBA_MODE = code(0x02100100, [0xE3A00404, 0xE2800C03, 0xE3A01040, 0xE5C01001]) + \
    code(0x02380068, [branch(0x02380068, 0x02100100)])


def build_rom(arm9=ARM9, arm7=ARM7):
    rom = bytearray(0x1000)
    rom[0x0C:0x10] = b"####"  # homebrew
    struct.pack_into("<8I", rom, 0x20, 0x200, 0x02000800, 0x02000800, 4 * len(arm9),
                     0x400, 0x02380000, 0x02380000, 4 * len(arm7))
    struct.pack_into("<%dI" % len(arm9), rom, 0x200, *arm9)
    struct.pack_into("<%dI" % len(arm7), rom, 0x400, *arm7)
    return bytes(rom)


def command(sessions, *argv, cwd, text=None, timeout=60, preexec=None):
    return subprocess.run([PROGRAM, *argv], cwd=cwd, input=text, capture_output=True,
                          timeout=timeout, preexec_fn=preexec,
                          env=dict(os.environ, BLOODMELON_DIR=sessions))


def processes(sessions):
    """The pids of the session processes of `sessions`."""
    found = []
    wanted = b"\0serve\0" + sessions.encode() + b"\0"
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            with open(f"/proc/{entry}/cmdline", "rb") as f:
                if wanted in f.read():
                    found.append(int(entry))
        except OSError:
            pass
    return found


def children(pid):
    try:
        with open(f"/proc/{pid}/task/{pid}/children") as f:
            return [int(c) for c in f.read().split()]
    except OSError:
        return []


def descriptors(pid):
    """What each descriptor of `pid` is open on."""
    found = {}
    try:
        for fd in os.listdir(f"/proc/{pid}/fd"):
            found[int(fd)] = os.readlink(f"/proc/{pid}/fd/{fd}")
    except OSError:
        pass
    return found


def session_descriptors(pid):
    """The descriptors of `pid` that only the process of a session may hold."""
    return [t for t in descriptors(pid).values()
            if t.startswith("socket:") or "signalfd" in t or t.endswith(".lock")]


def state(pid):
    """The state letter of `pid`, "" when it is gone."""
    try:
        with open(f"/proc/{pid}/stat") as f:
            return f.read().rsplit(") ", 1)[1][0]
    except OSError:
        return ""


def alive(pid):
    return state(pid) not in ("", "Z")


def stop(pid):
    """Stops `pid` and waits until it has stopped or ended."""
    os.kill(pid, signal.SIGSTOP)
    wait_for(lambda: not alive(pid) or state(pid) == "T")


def wait_for(found, timeout=10):
    """The first true value of `found()`, or the last one after `timeout` seconds."""
    until = time.monotonic() + timeout
    while not (value := found()) and time.monotonic() < until:
        time.sleep(0.002)
    return value


class Holder:
    """The lock and the socket of a session whose process is the test."""

    def __init__(self, sessions, name):
        os.makedirs(sessions, 0o700, exist_ok=True)
        self.path = os.path.join(sessions, name)
        self.lock = open(self.path + ".lock", "w")
        fcntl.flock(self.lock, fcntl.LOCK_EX)
        self.listener = None

    def listen(self):
        self.listener = socket.socket(socket.AF_UNIX)
        self.listener.bind(self.path + ".sock")
        self.listener.listen(8)
        self.listener.settimeout(20)

    def answer(self, reply):
        """Takes one request and answers it with `reply`, or with nothing."""
        connection, _ = self.listener.accept()
        with connection:
            connection.settimeout(20)
            request = json.loads(connection.makefile().readline())
            if reply is not None:
                connection.sendall(json.dumps(reply).encode() + b"\n")
        return request

    def leave(self):
        """Removes the files and releases the lock, as a session that ends does."""
        if self.listener:
            self.listener.close()
            os.unlink(self.path + ".sock")
        os.unlink(self.path + ".lock")
        self.lock.close()


def setUpModule():
    global MODULE, FILES
    MODULE = tempfile.mkdtemp(prefix="bm")
    FILES = os.path.join(MODULE, "files")
    os.makedirs(os.path.join(FILES, "bios"))
    pathlib.Path(FILES, "game.nds").write_bytes(build_rom())
    pathlib.Path(FILES, "bios", "bios9.bin").write_bytes(bytes(4096))
    pathlib.Path(FILES, "bios", "bios7.bin").write_bytes(bytes(16384))
    sessions = os.path.join(MODULE, "s")
    for argv in (["open", '{"session":"m","rom":"game.nds","bios":"bios"}'],
                 ["run", '{"session":"m","frames":3}'],
                 ["save", '{"session":"m","file":"state.mln"}'],
                 ["close", '{"session":"m"}']):
        done = command(sessions, *argv, cwd=FILES)
        if done.returncode != 0:
            raise AssertionError(f"{argv}: {done.stdout.decode()}")


def tearDownModule():
    shutil.rmtree(MODULE, ignore_errors=True)


class Case(unittest.TestCase):
    """Each test has its own sessions' directory and a copy of the files."""

    CONSOLE = {"state": "state.mln", "rom": "game.nds", "bios": "bios"}

    def setUp(self):
        self.dir = tempfile.mkdtemp(dir=MODULE)
        self.sessions = os.path.join(self.dir, "s")
        for name in ("state.mln", "game.nds"):
            os.link(os.path.join(FILES, name), os.path.join(self.dir, name))
        os.symlink(os.path.join(FILES, "bios"), os.path.join(self.dir, "bios"))

    def tearDown(self):
        left = processes(self.sessions)
        for pid in left:
            os.kill(pid, signal.SIGKILL)

    def raw(self, op, args=None, **kw):
        argv = [op] if args is None else [op, args if isinstance(args, str) else json.dumps(args)]
        return command(self.sessions, *argv, cwd=self.dir, **kw)

    def call(self, op, args=None, **kw):
        """The answer of an operation that must work."""
        done = self.raw(op, args, **kw)
        self.assertEqual(done.returncode, 0, done.stdout.decode() + done.stderr.decode())
        return json.loads(done.stdout)

    def refused(self, code, op, args=None, **kw):
        """The error of an operation that must fail with `code`."""
        done = self.raw(op, args, **kw)
        self.assertEqual(done.returncode, 1, done.stdout.decode())
        answer = json.loads(done.stdout)
        self.assertEqual(answer["ok"], False)
        self.assertEqual(answer["error"]["code"], code, answer["error"])
        self.assertTrue(answer["error"]["message"] and answer["error"]["next"])
        return answer["error"]

    def open(self, name, **more):
        return self.call("open", dict(self.CONSOLE, session=name, **more))

    def start(self, op, args):
        return subprocess.Popen([PROGRAM, op, json.dumps(args)], cwd=self.dir,
                                stdout=subprocess.PIPE,
                                env=dict(os.environ, BLOODMELON_DIR=self.sessions))

    def finish(self, client):
        out, _ = client.communicate(timeout=60)
        return client.returncode, json.loads(out)

    def status(self, name):
        for s in self.call("sessions")["sessions"]:
            if s["name"] == name:
                return s
        return None

    def wait_until_busy(self, name):
        until = time.monotonic() + 20
        while time.monotonic() < until:
            s = self.status(name)
            if s is not None and s["busy"]:
                return s
            time.sleep(0.01)
        self.fail(f"{name} did not start its run")

    def frame(self, name):
        """The frame the session is at."""
        return self.call("run", {"session": name, "frames": 0})["at"]

    def last(self, answer, name):
        return answer["trace"][name]["changes"][-1][2]

    def files_of(self, name):
        if not os.path.isdir(self.sessions):
            return []
        return sorted(f for f in os.listdir(self.sessions) if f.startswith(name + "."))


class Help(Case):
    def test_help_flags_are_exact_aliases_only_on_their_own(self):
        help_text = self.call("help")
        for flag in ("--help", "-h"):
            self.assertEqual(self.call(flag), help_text)
            self.refused("usage", flag, {})
        self.refused("usage", "--hel")
        self.refused("usage", "run", "--help")

    def test_every_example_runs_as_printed(self):
        shown = self.call("help")["operations"]
        bin_dir = os.path.join(self.dir, "path")
        os.mkdir(bin_dir)
        os.symlink(PROGRAM, os.path.join(bin_dir, "bloodmelon"))
        env = dict(os.environ, BLOODMELON_DIR=self.sessions,
                   PATH=bin_dir + os.pathsep + os.environ["PATH"])
        examples = [(name, part["example"]) for name, part in shown.items()]
        self.assertIn("mcp", shown)
        self.assertGreater(len(examples), 14)
        for name, example in examples:
            done = subprocess.run(["sh", "-c", example], cwd=self.dir, env=env,
                                  capture_output=True, timeout=60)
            self.assertEqual(done.returncode, 0, f"{name}: {done.stdout.decode()}")
            self.assertNotIn(b'"error"', done.stdout, name)
        self.assertEqual(self.call("sessions")["sessions"], [])

    def test_help_names_the_variable_of_the_directory(self):
        self.assertIn("$BLOODMELON_DIR", self.call("help")["sessions"]["files"])


class Arguments(Case):
    def test_unknown_or_missing_ones_are_errors(self):
        e = self.refused("usage", "rn")
        self.assertEqual(e["next"], "did you mean run?")
        e = self.refused("bad_request", "run", dict(self.CONSOLE, frams=1))
        self.assertEqual(e["next"], "did you mean frames?")
        self.refused("bad_request", "run", dict(self.CONSOLE, frames=True))
        self.refused("bad_request", "point", {"session": "a"})
        self.refused("bad_request", "close", {"session": "a", "force": True})
        self.refused("bad_request", "open", dict(self.CONSOLE))
        self.refused("bad_request", "open", dict(self.CONSOLE, session="../a"))
        self.refused("bad_json", "run", '{"frames":1')
        for argv in (["close", "{}", "{}"], ["run", "--stream", "x", "{}"]):
            done = command(self.sessions, *argv, cwd=self.dir)
            self.assertEqual(json.loads(done.stdout)["error"]["code"], "usage")

    def test_a_session_takes_no_files_of_its_own_in_a_run(self):
        self.open("a")
        self.refused("bad_request", "run", {"session": "a", "rom": "game.nds"})

    def test_a_failed_open_leaves_nothing(self):
        self.refused("no_file", "open", dict(self.CONSOLE, session="a", state="none.mln"))
        e = self.refused("bad_state", "open", dict(self.CONSOLE, session="a", state="game.nds"))
        self.assertIn("bad magic", e["message"])
        self.refused("expect_failed", "open",
                     dict(self.CONSOLE, session="a", expect=[[COUNT, "==", 0]]))
        self.assertEqual(self.files_of("a"), [])
        self.assertEqual(processes(self.sessions), [])

    def test_no_session_of_that_name(self):
        self.refused("no_session", "run", {"session": "a", "frames": 1})


class Inputs(Case):
    def run_from_state(self, **more):
        return self.call("run", dict(self.CONSOLE, **more))

    def keys(self, answer):
        return [(c[0], c[2]) for c in answer["trace"]["k"]["changes"]]

    def test_hold_and_repeat(self):
        answer = self.run_from_state(frames=9, trace={"k": KEYS}, inputs=[
            {"at": 1, "for": 1, "keys": ["A"], "every": 3, "times": 3}])
        self.assertEqual(self.keys(answer), [(0, 1023), (1, 1022), (2, 1023), (4, 1022),
                                             (5, 1023), (7, 1022), (8, 1023)])

    def test_a_list_frame_by_frame_and_touch(self):
        answer = self.run_from_state(frames=4, trace={"k": KEYS, "p": PEN}, inputs=[
            {"at": 0, "each": [["B"], [], {"keys": ["A"], "touch": [1, 2]}]}])
        self.assertEqual(self.keys(answer), [(0, 1021), (1, 1023), (2, 1022), (3, 1023)])
        self.assertEqual([(c[0], c[2]) for c in answer["trace"]["p"]["changes"]],
                         [(0, 127), (2, 63), (3, 127)])

    def test_mistakes_are_named(self):
        for inputs in ([{"at": 0, "keys": ["Z"]}], [{"at": 0, "times": 2}],
                       [{"at": 0, "keys": ["A"], "every": 1, "times": 5000}],
                       [{"at": 0, "each": [["A"]], "for": 2}]):
            e = self.refused("bad_request", "run", dict(self.CONSOLE, inputs=inputs))
            self.assertIn("inputs", e["message"])
        for inputs in ([{"at": 2, "for": 2, "keys": ["A"]}], [{"at": 0, "each": [["A"], [], [], []]}]):
            e = self.refused("bad_request", "run", dict(self.CONSOLE, frames=3, inputs=inputs))
            self.assertIn("frame 3", e["message"])
            self.assertIn("frame 2", e["next"])


class Arrays(Case):
    COMPARE = {"run": "vectors", "field_a": "first", "field_b": "second", "stride": 2, "bytes": 1}

    def record(self):
        # Two entries. Only the low bytes count. The padding also changes.
        pokes = []
        for frame, (a, b) in enumerate([(0x0101, 0), (0x0102, 0x0101), (0x0302, 0x0302), (0x0405, 0x0602)]):
            for name, word in [("0x02000500", a), ("0x02000600", b)]:
                data = (word & 255) | ((word >> 8) << 16) | (frame << 8)
                pokes.append({"at": frame, "addr": name + "@u32", "value": data})
        self.call("run", dict(self.CONSOLE, frames=4, keep="vectors", pokes=pokes,
                              trace={"first": "0x02000500@hex:4", "second": "0x02000600@hex:4",
                                     "number": "0x02000600@u16", "small": "0x02000600@hex:2"}))
        return pathlib.Path(self.dir, "vectors")

    def test_lag_counts_keep_unchanged_entries_out_of_unique_matches(self):
        path = self.record()
        got = self.call("compare_arrays", self.COMPARE)
        self.assertEqual(got["id"]["rom"], json.loads(path.read_text())["id"]["rom"])
        self.assertEqual((got["first"], got["last"], got["compared"], got["changed"]), (1, 3, 6, 4))
        self.assertEqual(got["changed_unmatched"], 1)
        self.assertEqual(got["lags"], [
            {"lag": 0, "matched": 3, "percent": 50, "changed_matched": 1, "changed_only": 1},
            {"lag": 1, "matched": 4, "percent": 66.67, "changed_matched": 2, "changed_only": 2}])
        # At frame 3 entry 0 equals both older versions.
        older = self.call("compare_arrays", dict(self.COMPARE, lags=[2, 0, 1], frames=[1, 3]))
        self.assertEqual((older["first"], older["compared"], older["changed"]), (3, 2, 2))
        self.assertEqual([r["changed_matched"] for r in older["lags"]], [1, 0, 1])
        self.assertEqual([r["changed_only"] for r in older["lags"]], [0, 0, 0])
        self.assertEqual(older["changed_unmatched"], 1)

    def test_skip_lag_frames_and_carry_value_through_unchanged_rows(self):
        path = self.record()
        run = json.loads(path.read_text())
        run["lag_frames"] = [1]
        run["trace"]["first"]["changes"].pop(2)
        path.write_text(json.dumps(run))
        counts = self.call("compare_arrays", dict(self.COMPARE, skip_lag_frames=True))
        self.assertEqual((counts["first"], counts["last"], counts["compared"]), (2, 3, 4))
        self.assertEqual((counts["changed"], counts["changed_unmatched"]), (3, 1))
        self.assertEqual([v["changed_only"] for v in counts["lags"]], [1, 1])
        self.assertEqual(counts["skipped_lag_frames"], 1)
        whole = self.call("compare_arrays", self.COMPARE)
        self.assertEqual((whole["compared"], whole["skipped_lag_frames"]), (6, 0))

    def test_refuse_incompatible_arrays_or_a_missing_pair_of_frames(self):
        self.record()
        for change in ({"lags": []}, {"lags": [1, 1]}, {"lags": [-1]}, {"lags": [1.5]},
                       {"stride": 0}, {"bytes": 3}, {"stride": 3}, {"frames": [3, 1]},
                       {"field_a": "unknown"}, {"field_b": "number"}, {"field_a": "small"},
                       {"lags": list(range(33))}, {"skip_lag_frames": 1}, {"stride_": 4}):
            self.refused("bad_request", "compare_arrays", dict(self.COMPARE, **change))
        for change in ({"frames": [1, 1]}, {"lags": [4]}):
            self.refused("too_short", "compare_arrays", dict(self.COMPARE, **change))

    def test_refuse_a_shortened_or_unreadable_trace(self):
        path = self.record()
        text = path.read_text()
        padding = json.loads(text)
        padding["trace"]["second"]["changes"][1][2] = "01??01??"
        path.write_text(json.dumps(padding))
        self.assertEqual(self.call("compare_arrays", self.COMPARE)["compared"], 6)
        for value in ("001x0000", "??000000", "000", "0000", "", None):
            broken = json.loads(text)
            broken["trace"]["second"]["changes"][1][2] = value
            path.write_text(json.dumps(broken))
            self.refused("bad_run", "compare_arrays", self.COMPARE)
        for change in ("gap", "more", "duplicate"):
            broken = json.loads(text)
            trace = broken["trace"]["first"]
            if change == "gap":
                trace["changes"].pop(0)
            elif change == "more":
                trace["more"] = 1
            else:
                trace["changes"][1][0] = 0
            path.write_text(json.dumps(broken))
            self.refused("bad_run", "compare_arrays", self.COMPARE)


class LiveMedia(Case):
    def test_current_picture_does_not_run_a_frame(self):
        pathlib.Path(self.dir, "steps.nds").write_bytes(build_rom(COLOUR9, LEVEL7))
        boot = {"rom": "steps.nds", "bios": "bios"}
        self.call("open", dict(boot, session="now", pictures=True))
        run = {"session": "now", "hashes": True}
        past = self.call("run", dict(run, frames=3, keep="past", media={"png": "past.png"}))
        current = dict(run, frames=0, media={"png": "now.png"})
        self.refused("bad_request", "run", dict(current, media={"pictures": True, "sound": True}))
        peek = self.call("run", dict(current, keep="here"))
        self.assertEqual(peek["frames"], 0)
        self.assertEqual(peek["hashes"], past["hashes"][-1:])
        clocks = json.loads(pathlib.Path(self.dir, "here").read_text())["clocks"]
        self.assertEqual(clocks, json.loads(pathlib.Path(self.dir, "past").read_text())["clocks"][-1:])
        last = dict(past["media"]["last"], frame=0)
        self.assertEqual(peek["media"]["rows"], [last])
        self.assertEqual(peek["media"]["last"], last)
        self.assertEqual(pathlib.Path(self.dir, "now.png").read_bytes(),
                         pathlib.Path(self.dir, "past.png").read_bytes())
        query = self.call("query", {"source": "media", "run": "here", "fields": ["top", "bottom"]})
        self.assertEqual(query["rows"], [[0, last["top"], last["bottom"]]])
        self.refused("file_exists", "run", current)
        self.call("point", {"session": "now", "name": "third"})
        after = self.call("run", dict(run, frames=1, media={"sound": True}))
        control = self.call("run", dict(boot, frames=4, hashes=True, media={"pictures": True, "sound": True}))
        self.assertNotEqual(last["top"], control["media"]["last"]["top"])
        self.assertEqual(after["hashes"], control["hashes"][-1:])
        self.assertEqual(after["media"]["last"]["audio"], control["media"]["last"]["audio"])
        self.call("back", {"session": "now", "point": "third"})
        restored = self.call("run", dict(current, media={"pictures": True}))
        self.assertEqual(restored["media"]["last"], last)
        self.assertEqual(restored["hashes"], peek["hashes"])
        self.call("close", {"session": "now"})

    def test_last_picture_and_stereo_match_across_calls_and_rewind(self):
        both = {"pictures": True, "sound": True}
        whole = self.call("run", dict(self.CONSOLE, frames=5, media=both, hashes=True))
        self.assertEqual(whole["hashes"], self.call("run", dict(self.CONSOLE, frames=5, hashes=True))["hashes"])
        rows = whole["media"]["rows"]
        self.assertEqual([r["frame"] for r in rows], list(range(5)))
        for row in rows:
            self.assertTrue(750 < row["samples"] < 850)
            for k in ("top", "bottom", "audio"):
                self.assertRegex(row[k], r"^[0-9a-f]{16}$")
        self.open("p", pictures=True)
        self.call("run", {"session": "p", "frames": 3})
        self.call("point", {"session": "p", "name": "before"})
        for take in ("a", "b"):
            name = take + ".png"
            result = self.call("run", {"session": "p", "frames": 2, "media": {"png": name, "sound": True}})
            media = result["media"]
            self.assertEqual(media["rows"], [dict(rows[i], frame=i - 3) for i in (3, 4)])
            self.assertEqual(media["png"], name)
            self.call("back", {"session": "p", "point": "before"})
        a = pathlib.Path(self.dir, "a.png").read_bytes()
        self.assertEqual(a, pathlib.Path(self.dir, "b.png").read_bytes())
        self.assertEqual(a[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(struct.unpack_from(">II", a, 16), (256, 384))
        self.refused("file_exists", "run", {"session": "p", "frames": 1, "media": {"png": "a.png"}})
        self.assertEqual(self.call("run", {"session": "p", "frames": 1, "media": both})["media"]["rows"][0],
                         dict(rows[3], frame=0))
        self.call("close", {"session": "p"})

    def test_media_queries_compare_by_frame_and_notice_missing_rows(self):
        a = self.call("run", dict(self.CONSOLE, frames=6, keep="a", media={"sound": True, "pictures": True}))
        args = {"source": "media", "fields": ["top", "audio"]}
        got = self.call("query", dict(args, run="a", offset=5))
        last = a["media"]["last"]
        self.assertEqual(got["rows"], [[5, last["top"], last["audio"]]])
        self.call("run", dict(self.CONSOLE, frames=6, keep="b", media={"sound": True, "pictures": True},
                              **{"from": 2}))
        comparison = self.call("compare", dict(args, a="a", b="b"))
        self.assertEqual(comparison["compared"], 4)
        self.assertFalse(comparison["identical"])
        self.assertEqual(comparison["fields"]["audio"]["differing"], 0)
        b = pathlib.Path(self.dir, "b")
        kept = json.loads(b.read_text())
        kept["media"]["rows"][1]["audio"] = "0123456789abcdef"
        b.write_text(json.dumps(kept))
        diff = self.call("compare", dict(args, a="a", b="b"))
        self.assertEqual(diff["fields"]["audio"]["first"]["frame"], 3)
        del kept["media"]["rows"][1]
        b.write_text(json.dumps(kept))
        self.refused("bad_run", "compare", dict(args, a="a", b="b"))

    def test_media_limits_and_checks(self):
        for media in ({}, True, {"picture": True}, {"pictures": 1}, {"sound": False},
                      {"png": ""}, {"png": "one\x00two"}, {"png": "x", "pictures": False}):
            self.refused("bad_request", "run", dict(self.CONSOLE, frames=1, media=media))
        self.refused("bad_request", "run", dict(self.CONSOLE, frames=0, media={"sound": True}))
        self.refused("bad_request", "run", dict(self.CONSOLE, frames=1, keep="x", media={"png": "x"}))
        self.open("n")
        self.refused("picture_unavailable", "run", {"session": "n", "frames": 4, "media": {"pictures": True}})
        reply = self.call("run", {"session": "n", "frames": 142, "from": 2, "media": {"sound": True}})
        report = reply["media"]
        page = self.call("query", {"run": reply["kept_in"], "source": "media", "offset": 139, "fields": ["audio"]})
        self.assertEqual(page["rows"], [[141, report["last"]["audio"]]])
        self.call("close", {"session": "n"})
        self.assertEqual(report["rows"][0]["frame"], 2)
        self.assertEqual(report["last"]["frame"], 141)
        self.assertGreater(report["omitted"], 0)
        self.assertEqual(len(report["rows"]) + report["omitted"], 140)
        self.assertNotIn("top", report["last"])


class LinesOfTheEngines(Case):
    """media.gpu: what the 2D engines read for each line."""

    FILES = ["gpu-blobs.bin", "gpu-blobs.tsv", "gpu-frames.tsv", "gpu-media.json",
             "gpu-post.bin", "gpu-spans.tsv", "gpu-vram-sets.tsv"]

    def folder(self, name):
        there = pathlib.Path(self.dir, name)
        files = {f.name: f.read_bytes() for f in there.iterdir()}
        self.assertEqual(sorted(files), self.FILES)
        return files

    def lines(self, name, **more):
        """The answer of a run that records, and its files."""
        media = dict(more.pop("media", {}), gpu=name)
        answer = self.call("run", dict(dict(self.CONSOLE, media=media), **more))
        files = self.folder(name)
        self.assertEqual(answer["gpu_media"], {
            "folder": name, "frames": json.loads(files["gpu-media.json"])["frames"],
            "bytes": sum(map(len, files.values()))})
        return answer, files

    def console_frames(self, files):
        return [int(r.split("\t")[1]) for r in files["gpu-frames.tsv"].decode().splitlines()[1:]]

    def test_a_recording_changes_nothing_else(self):
        run = dict(self.CONSOLE, frames=5, hashes=True, trace={"n": COUNT}, max_hits=9,
                   breaks=[{"name": "key", "pc": "0x02000820", "cpu": 9}],
                   watches=[{"name": "ctr", "addr": "0x02000000", "len": 4}])
        answer, alone = self.lines("alone", **dict(run, keep="with"))
        plain = self.call("run", dict(run, keep="without"))
        self.assertNotIn("gpu_media", plain)
        del answer["gpu_media"]
        self.assertEqual(dict(answer, kept_in=""), dict(plain, kept_in=""))
        self.assertEqual(pathlib.Path(self.dir, "with").read_bytes(),
                         pathlib.Path(self.dir, "without").read_bytes())
        both = {"pictures": True, "sound": True}
        drawn, files = self.lines("drawn", frames=5, media=dict(both, png="last.png"))
        self.assertEqual(files, alone)
        control = self.call("run", dict(self.CONSOLE, frames=5, media=both))
        self.assertEqual(drawn["media"]["rows"], control["media"]["rows"])
        first = control["media"]["rows"][0]["console_frame"]
        self.assertEqual(self.console_frames(alone), list(range(first, first + 5)))
        self.assertEqual(len(alone["gpu-post.bin"]), 5 * 4096)

    def test_it_works_beside_a_capture(self):
        record = {"pictures": True, "sound": True}
        self.lines("lines", frames=4, record=dict(record, file="with.cap"))
        self.call("run", dict(self.CONSOLE, frames=4, record=dict(record, file="without.cap")))
        self.assertEqual(pathlib.Path(self.dir, "with.cap").read_bytes(),
                         pathlib.Path(self.dir, "without.cap").read_bytes())

    def test_it_has_the_observed_frames(self):
        whole = self.console_frames(self.lines("whole", frames=6)[1])
        self.assertEqual(self.console_frames(self.lines("end", frames=6, **{"from": 4})[1]), whole[4:])
        answer, files = self.lines("early", frames=6, until=[KEYS, "==", 1022],
                                   inputs=[{"at": 2, "keys": ["A"]}])
        self.assertEqual((answer["stopped"], answer["frames"]), ("until", 3))
        self.assertEqual(self.console_frames(files), whole[:3])

    def test_sessions_and_batches(self):
        whole = self.lines("whole", frames=5)[1]
        self.open("a")
        run = {"session": "a", "frames": 3}
        first = self.call("run", dict(run, media={"gpu": "first"}))
        self.assertEqual(first["gpu_media"]["frames"], 3)
        self.call("point", {"session": "a", "name": "p"})
        for name in ("second", "again"):
            self.call("run", dict(run, frames=2, media={"gpu": name}))
            self.call("back", {"session": "a", "point": "p"})
        self.assertEqual(self.folder("second"), self.folder("again"))
        for name in ("gpu-post.bin", "gpu-spans.tsv", "gpu-blobs.bin"):
            self.assertTrue(whole[name].startswith(self.folder("first")[name]))
        self.assertEqual(whole["gpu-post.bin"],
                         self.folder("first")["gpu-post.bin"] + self.folder("second")["gpu-post.bin"])
        # a run without it goes on after one that had it
        self.call("run", dict(run, frames=2))
        self.assertEqual(self.frame("a"), 5)
        self.call("close", {"session": "a"})
        one, clash, two = (dict(media={"gpu": n}) for n in ("one", "./one", "two"))
        result = self.raw("batch", dict(self.CONSOLE, frames=5, variants=[one, clash, two]))
        rows = [v["result"] for v in json.loads(result.stdout)["variants"]]
        self.assertEqual([v.get("error", {}).get("code") for v in rows], [None, "bad_request", None])
        self.assertEqual(rows[2]["gpu_media"]["folder"], "two")
        self.assertEqual((self.folder("one"), self.folder("two")), (whole, whole))

    def test_a_line_read_error_leaves_the_session_at_the_frame_boundary(self):
        # Once, when VCOUNT reaches 50, set it to 20. The first bad line is 51.
        write_vcount = [
            0xE3A00301,  # mov r0, #0x04000000
            0xE3A06014,  # mov r6, #20
            0xE3A08032,  # mov r8, #50
            0xE1D050B6,  # ldrh r5, [r0, #6]
            0xE1550008,  # cmp r5, r8
            0x01C060B6,  # strheq r6, [r0, #6]
            0x03A08A01,  # moveq r8, #0x1000
            0xEAFFFFFA,  # b ldrh
        ]
        pathlib.Path(self.dir, "change.nds").write_bytes(build_rom(write_vcount))
        boot = {"rom": "change.nds", "bios": "bios"}
        self.call("open", dict(boot, session="move"))
        error = self.refused("record_failed", "run",
                             {"session": "move", "frames": 3, "media": {"gpu": "x"}})
        self.assertIn("engine A composes line 20, not 51", error["message"])
        self.assertFalse(pathlib.Path(self.dir, "x").exists())
        next_frame = self.call("run", {"session": "move", "frames": 1, "hashes": True})
        control = self.call("run", dict(boot, frames=2, hashes=True))
        self.assertEqual(self.frame("move"), 2)
        self.assertEqual(next_frame["hashes"], control["hashes"][1:])
        self.call("close", {"session": "move"})

    def test_stop_before_first_requested_line_produces_no_recording(self):
        run = dict(self.CONSOLE, frames=6, until=[KEYS, "==", 1022],
                   inputs=[{"at": 1, "keys": ["A"]}], **{"from": 4})
        plain = self.call("run", run)
        self.assertEqual((plain["stopped"], plain["frames"]), ("until", 2))
        self.assertEqual(self.call("run", dict(run, media={"gpu": "x"})), plain)
        self.assertFalse(pathlib.Path(self.dir, "x").exists())

    def test_a_later_export_error_preserves_the_completed_gpu_recording(self):
        _, expected = self.lines("ok", frames=2)
        self.refused("io", "run", dict(self.CONSOLE, frames=2,
                                        media={"gpu": "lines", "png": "missing/output.png"}))
        self.assertEqual(self.folder("lines"), expected)
        # A missing keep directory is refused before the run.
        self.refused("io", "run", dict(self.CONSOLE, frames=2, keep="missing/output.json",
                                        media={"gpu": "absent"}))
        self.assertFalse(pathlib.Path(self.dir, "absent").exists())

    def test_what_is_refused_makes_no_folder(self):
        before = sorted(os.listdir(self.dir))
        for media in ({"gpu": ""}, {"gpu": True}, {"gpu": "a\x00b"}, {"gpu": "x", "png": "./x"}):
            self.refused("bad_request", "run", dict(self.CONSOLE, frames=1, media=media))
        lines = {"media": {"gpu": "x"}}
        self.refused("bad_request", "run", dict(self.CONSOLE, frames=0, **lines))
        self.refused("bad_request", "run", dict(self.CONSOLE, frames=1, keep="./x", **lines))
        self.refused("bad_request", "run", dict(self.CONSOLE, frames=1, record={"file": "./x"}, **lines))
        self.refused("expect_failed", "run", dict(self.CONSOLE, frames=1, expect=[[COUNT, "==", 77]], **lines))
        self.refused("io", "run", dict(self.CONSOLE, frames=1, media={"gpu": "no/x"}))
        self.assertEqual(sorted(os.listdir(self.dir)), before)
        there = pathlib.Path(self.dir, "x")
        there.mkdir()
        self.refused("file_exists", "run", dict(self.CONSOLE, frames=1, record={"file": "r.cap"}, **lines))
        self.assertEqual(list(there.iterdir()), [])
        self.assertFalse(os.path.exists(os.path.join(self.dir, "r.cap")))

    def test_a_failure_leaves_no_folder(self):
        def no_room():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (1 << 20, 1 << 20))

        before = sorted(os.listdir(self.dir))
        # gpu-post.bin takes 4 KiB a frame
        run = dict(self.CONSOLE, frames=300, media={"gpu": "x"})
        error = self.refused("record_failed", "run", run, preexec=no_room)
        self.assertIn("x/gpu-post.bin: File too large", error["message"])
        self.assertEqual(sorted(os.listdir(self.dir)), before)
        # on frame 3 the held poke has lost its pointer
        error = self.refused("poke_failed", "run", dict(run, frames=9, pokes=[
            {"at": 0, "addr": "0x02000100@u32", "value": 0x02200000},
            {"at": 3, "addr": "0x02000100@u32", "value": 0},
            {"at": 0, "addr": "[0x02000100]@u8", "value": 1, "hold": True}]))
        self.assertEqual(sorted(os.listdir(self.dir)), before)

    def test_a_killed_run_leaves_no_description(self):
        client = self.start("run", dict(self.CONSOLE, frames=LONG, media={"gpu": "x"}))
        after = pathlib.Path(self.dir, "x", "gpu-post.bin")
        self.assertTrue(wait_for(lambda: after.exists() and after.stat().st_size >= 8192))
        client.kill()
        client.communicate()
        self.assertEqual(sorted(p.name for p in after.parent.iterdir()),
                         [n for n in self.FILES if n != "gpu-media.json"])


class Sessions(Case):
    def test_refused_pictures_cannot_crash_a_run_with_load_reads(self):
        self.open("a")
        q = {"session": "a", "frames": 1, "media": {"pictures": True}, "at_load": {"n": COUNT}}
        self.refused("picture_unavailable", "run", q)
        self.assertEqual(self.frame("a"), 0)
        self.assertEqual(self.call("run", {"session": "a", "frames": 1})["at"], 1)

    def test_a_failed_open_does_not_advertise_a_dead_session(self):
        failed = self.raw("open", dict(self.CONSOLE, session="a", expect=[[COUNT, "==", 0]]))
        answer = json.loads(failed.stdout)
        self.assertEqual((failed.returncode, answer["error"]["code"]), (1, "expect_failed"))
        self.assertNotIn("pid", answer)
        self.assertNotIn("session", answer)
        self.assertEqual(self.call("sessions")["sessions"], [])

    def test_hashes_can_be_queried_and_compared_without_losing_their_frames(self):
        a = self.call("run", dict(self.CONSOLE, frames=5, hashes=True, keep="a"))
        self.call("run", dict(self.CONSOLE, frames=5, hashes=True, keep="b", **{"from": 2}))
        query = {"source": "hashes", "run": "b"}
        page = self.call("query", dict(query, offset=1))
        self.assertEqual(page["columns"], ["frame", "hash"])
        self.assertEqual(page["rows"], [[i, a["hashes"][i]] for i in (3, 4)])
        compare = {"source": "hashes", "a": "a", "b": "b"}
        diff = self.call("compare", compare)
        self.assertEqual((diff["compared"], diff["fields"]["hash"]["differing"]), (3, 0))
        b = pathlib.Path(self.dir, "b")
        kept = json.loads(b.read_text())
        changed = kept["hashes"].copy()
        changed[1] = "0123456789abcdef"
        b.write_text(json.dumps(dict(kept, hashes=changed)))
        self.assertEqual(self.call("compare", compare)["fields"]["hash"]["first"]["frame"], 3)
        for bad in ({"hashes": changed[:-1]}, {"more_hashes": "1 more"},
                    {"hashes": changed[:2] + ["x" * 16]}, {"hashes": changed[:2] + [5]}):
            b.write_text(json.dumps(dict(kept, **bad)))
            self.refused("bad_run", "query", query)
        self.open("s")
        now = self.call("run", {"session": "s", "frames": 0, "hashes": True, "keep": "now"})
        self.assertEqual(self.call("query", dict(query, run="now"))["rows"], [[0, now["hashes"][0]]])

    def test_runs_go_on_and_points_return(self):
        """A run split into parts, with points and returns between them, leaves the same
        hash after every frame as one run."""
        inputs = [{"at": 3, "for": 6, "keys": ["A"]}]
        whole = self.call("run", dict(self.CONSOLE, frames=12, hashes=True, inputs=inputs,
                                      trace={"k": KEYS}))["hashes"]
        self.assertEqual(len(set(whole)), 12)
        late = dict(self.CONSOLE, frames=12, hashes=True, inputs=inputs)
        late["from"] = 5
        self.assertEqual(self.call("run", late)["hashes"], whole[5:])
        self.open("a")

        def part(frames, at, length):
            args = {"session": "a", "frames": frames, "hashes": True}
            if length:
                args["inputs"] = [{"at": at, "for": length, "keys": ["A"]}]
            return self.call("run", args)

        self.assertEqual(part(4, 3, 1)["hashes"], whole[0:4])
        self.call("point", {"session": "a", "name": "p"})
        second = part(3, 0, 3)
        self.assertEqual(second["hashes"], whole[4:7])
        self.assertEqual((second["session_frame"], second["at"]), (4, 7))
        self.call("point", {"session": "a", "name": "q"})
        self.assertEqual(part(5, 0, 2)["hashes"], whole[7:12])
        self.assertEqual(self.call("back", {"session": "a", "point": "q"})["frame"], 7)
        self.assertEqual(part(5, 0, 2)["hashes"], whole[7:12])
        self.call("back", {"session": "a", "point": "p"})
        self.assertEqual(part(8, 0, 5)["hashes"], whole[4:12])

    def test_the_firmware_is_there_after_every_start(self):
        """The ARM7 keeps reading the flash into main RAM. A console without its image
        reads zeros over the junk put there."""
        junk = {"frames": 2, "pokes": [{"at": 0, "addr": FIRMWARE, "value": 0x55555555}],
                "trace": {"f": FIRMWARE}}

        def check(answer):
            self.assertEqual(self.last(answer, "f"), FIRMWARE_WORD)

        check(self.call("run", dict(self.CONSOLE, **junk)))
        check(self.call("run", dict(rom="game.nds", bios="bios", **junk)))
        self.open("a")
        self.call("point", {"session": "a", "name": "p"})
        check(self.call("run", dict(junk, session="a")))
        self.call("back", {"session": "a", "point": "p"})
        check(self.call("run", dict(junk, session="a")))
        self.call("branch", {"session": "a", "point": "p", "as": "b"})
        check(self.call("run", dict(junk, session="b")))
        answer = self.call("batch", dict(junk, session="a", point="p", variants=[
            {"name": "shared"}, {"name": "own", "state": "state.mln"}]))
        for variant in answer["variants"]:
            check(variant["result"])

    def test_branches_go_their_own_ways(self):
        self.open("a")
        self.call("run", {"session": "a", "frames": 2})
        self.call("point", {"session": "a", "name": "p"})
        self.call("run", {"session": "a", "frames": 3})
        self.call("point", {"session": "a", "name": "other"})
        made = self.call("branch", {"session": "a", "point": "p", "as": "b"})
        self.assertEqual((made["session"], made["from"], made["frame"]), ("b", "a", 2))
        self.assertEqual(self.call("points", {"session": "b"})["points"], [])
        self.assertEqual(self.call("branch", {"session": "a", "as": "c"})["frame"], 5)
        read = {"frames": 0, "at_load": {"n": COUNT}}
        counts = {s: self.call("run", dict(read, session=s))["at_load"]["n"] for s in "abc"}
        self.assertEqual(counts["a"], counts["c"])
        self.assertLess(counts["b"], counts["a"])
        self.call("run", {"session": "b", "frames": 1,
                          "pokes": [{"at": 0, "addr": COUNT, "value": 0}]})
        self.assertEqual(self.call("run", dict(read, session="a"))["at_load"]["n"], counts["a"])
        self.refused("session_exists", "branch", {"session": "a", "as": "b"})
        self.refused("session_exists", "open", dict(self.CONSOLE, session="b"))
        self.refused("no_point", "branch", {"session": "a", "point": "r", "as": "d"})
        self.assertEqual(self.frame("b"), 3)

    def test_two_sessions_with_the_same_files(self):
        self.open("a")
        self.open("b")
        clients = [self.start("run", {"session": s, "frames": 20, "trace": {"n": COUNT},
                                      "pokes": [{"at": 0, "addr": COUNT, "value": v}]})
                   for s, v in (("a", 0), ("b", 1 << 30))]
        low, high = [self.last(self.finish(c)[1], "n") for c in clients]
        self.assertEqual(high - low, 1 << 30)

    def test_save_is_a_savestate_and_never_writes_over(self):
        self.open("a")
        self.call("run", {"session": "a", "frames": 4})
        saved = self.call("save", {"session": "a", "file": "four.mln"})
        self.assertIn("firmware", saved["note"])
        read = self.call("run", dict(self.CONSOLE, state="four.mln", frames=0,
                                     at_load={"n": COUNT}))
        here = self.call("run", {"session": "a", "frames": 0, "at_load": {"n": COUNT}})
        self.assertEqual(read["at_load"], here["at_load"])
        before = os.path.getsize(os.path.join(self.dir, "four.mln"))
        self.refused("file_exists", "save", {"session": "a", "file": "four.mln"})
        self.refused("file_exists", "save", {"session": "a", "file": "game.nds"})
        self.assertEqual(os.path.getsize(os.path.join(self.dir, "game.nds")), 0x1000)
        self.assertEqual(os.path.getsize(os.path.join(self.dir, "four.mln")), before)
        self.call("save", {"session": "a", "file": "four.mln", "replace": True})
        self.refused("bad_request", "run", {"session": "a", "keep": "four.mln"})
        # the session stayed where it was, also for a point it saved
        self.call("point", {"session": "a", "name": "p"})
        self.call("run", {"session": "a", "frames": 2})
        self.assertEqual(self.call("save", {"session": "a", "point": "p",
                                            "file": "p.mln"})["frame"], 4)
        self.assertEqual(self.frame("a"), 6)

    def test_points_are_bounded_named_and_dropped(self):
        self.open("a", points_mb=17)
        first = self.call("point", {"session": "a", "name": "one"})
        self.assertGreater(first["bytes"], 4 << 20)
        self.call("point", {"session": "a", "name": "two"})
        self.refused("points_full", "point", {"session": "a", "name": "three"})
        self.refused("point_exists", "point", {"session": "a", "name": "two"})
        self.call("point", {"session": "a", "name": "two", "replace": True})
        listed = self.call("points", {"session": "a"})
        self.assertEqual([p["name"] for p in listed["points"]], ["one", "two"])
        self.assertEqual(listed["total_bytes"], 2 * first["bytes"])
        page = self.call("points", {"session": "a", "limit": 1})
        self.assertEqual(page["points"], listed["points"][:1])
        self.assertEqual(page["total_bytes"], listed["total_bytes"])
        self.assertTrue(page["cut"])
        last = self.call("points", page["next"])
        self.assertEqual(last["points"], listed["points"][1:])
        self.assertNotIn("next", last)
        self.assertEqual(self.call("points", {"session": "a", "offset": 5})["points"], [])
        self.assertEqual(self.call("drop", {"session": "a", "point": "one"})["total_bytes"],
                         first["bytes"])
        self.refused("no_point", "back", {"session": "a", "point": "one"})
        self.call("point", {"session": "a", "name": "three"})

    def test_a_long_reply_is_cut_and_kept(self):
        self.open("a")
        walk = {"array": "0x02000000", "stride": 4, "count": 3000, "fields": {"x": "0@u32"}}
        done = self.raw("run", {"session": "a", "frames": 1, "walks": {"w": walk}})
        self.assertEqual(done.returncode, 0, done.stdout[:400])
        self.assertLessEqual(len(done.stdout), 48001)
        answer = json.loads(done.stdout)
        kept = answer["kept_in"]
        rows = self.call("query", {"run": kept, "source": "walk:w", "limit": 1,
                                   "offset": 2999, "fields": ["x"]})
        self.assertEqual(len(rows["rows"]), 1)
        self.call("close", {"session": "a"})
        self.assertEqual(self.files_of("a"), [])

    def test_stop_ends_a_long_run_and_others_wait(self):
        self.open("a")
        long = self.start("run", {"session": "a", "frames": LONG})
        self.wait_until_busy("a")
        queued = self.start("run", {"session": "a", "frames": 1})
        time.sleep(0.2)
        self.assertIsNone(queued.poll())
        self.assertEqual(self.call("stop", {"session": "a"}), {"ok": True, "running": True})
        code, answer = self.finish(long)
        self.assertEqual((code, answer["stopped"]), (0, "stop"))
        self.assertTrue(0 < answer["frames"] < LONG)
        code, after = self.finish(queued)
        self.assertEqual((code, after["session_frame"]), (0, answer["frames"]))
        self.assertEqual(self.call("stop", {"session": "a"}), {"ok": True, "running": False})

    def test_close_ends_a_long_run_first(self):
        self.open("a")
        long = self.start("run", {"session": "a", "frames": LONG})
        self.wait_until_busy("a")
        self.call("close", {"session": "a"})
        self.assertEqual(self.finish(long)[1]["stopped"], "stop")
        self.assertEqual(self.files_of("a"), [])

    def test_a_client_killed_in_mid_call_leaves_the_session(self):
        self.open("a")
        client = self.start("run", {"session": "a", "frames": 150})
        self.wait_until_busy("a")
        client.kill()
        client.communicate()
        self.assertEqual(self.frame("a"), 150)

    def test_a_reply_to_a_client_that_is_gone(self):
        self.open("a")
        self.send(b'{"protocol":1,"op":"run","args":{"session":"a","frames":5}}\n')
        self.assertEqual(self.frame("a"), 5)

    def send(self, line):
        with socket.socket(socket.AF_UNIX) as s:
            s.connect(os.path.join(self.sessions, "a.sock"))
            s.sendall(line)

    def test_a_request_without_an_answer_is_not_sent_again(self):
        os.mkdir(self.sessions, 0o700)
        taken = []
        with socket.socket(socket.AF_UNIX) as listener, \
                open(os.path.join(self.sessions, "a.lock"), "w") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            listener.bind(os.path.join(self.sessions, "a.sock"))
            listener.listen(8)
            client = self.start("run", {"session": "a", "frames": 1})
            listener.settimeout(20)
            while client.poll() is None:
                if not select.select([listener], [], [], 0.05)[0]:
                    continue
                connection, _ = listener.accept()
                with connection:
                    taken.append(connection.recv(65536))
            code, answer = self.finish(client)
        self.assertEqual((code, answer["error"]["code"]), (1, "no_answer"))
        self.assertEqual(len(taken), 1)

    def test_a_request_cut_in_the_middle_is_dropped(self):
        self.open("a")
        self.send(b'{"protocol":1,"op":"close","args":{"session":"a"}}')
        self.assertEqual(self.frame("a"), 0)
        with socket.socket(socket.AF_UNIX) as s:
            s.settimeout(20)
            s.connect(os.path.join(self.sessions, "a.sock"))
            s.sendall(b"not json\n")
            self.assertEqual(json.loads(s.makefile().readline())["error"]["code"], "bad_json")
        self.assertEqual(self.frame("a"), 0)

    def test_old_sessions_must_notice_a_request_to_keep_sprite_lines(self):
        # An older server treats back as a plain restore and ignores new
        # arguments. It rejects a new protocol before changing the console.
        os.mkdir(self.sessions, 0o700)
        with socket.socket(socket.AF_UNIX) as listener, \
                open(os.path.join(self.sessions, "a.lock"), "w") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            listener.bind(os.path.join(self.sessions, "a.sock"))
            listener.listen(2)
            listener.settimeout(20)
            for extra, protocol in (({}, 1), ({"keep_sprite_lines": True}, 2)):
                client = self.start("back", dict(session="a", point="initial", **extra))
                with listener.accept()[0] as channel:
                    channel.settimeout(20)
                    with channel.makefile() as f:
                        request = json.loads(f.readline())
                    self.assertEqual(request["op"], "back")
                    self.assertEqual(request["protocol"], protocol)
                    channel.sendall(b'{"ok":true}\n')
                code, _ = self.finish(client)
                self.assertEqual(code, 0)

    def test_another_build_is_told_to_reopen(self):
        self.open("a")
        with socket.socket(socket.AF_UNIX) as s:
            s.settimeout(20)
            s.connect(os.path.join(self.sessions, "a.sock"))
            s.sendall(b'{"protocol":0,"op":"run","args":{}}\n')
            self.assertEqual(json.loads(s.makefile().readline())["error"]["code"], "version")

    def test_a_session_killed_in_mid_run(self):
        pid = self.open("a")["pid"]
        client = self.start("run", {"session": "a", "frames": LONG})
        self.wait_until_busy("a")
        os.kill(pid, signal.SIGKILL)
        code, answer = self.finish(client)
        self.assertEqual((code, answer["error"]["code"]), (1, "session_crashed"))
        self.assertEqual(self.files_of("a"), [])
        self.refused("no_session", "run", {"session": "a", "frames": 1})
        self.open("a")

    def test_sessions_reports_and_removes_a_crashed_one(self):
        pid = self.open("a")["pid"]
        self.open("b")
        os.kill(pid, signal.SIGKILL)
        time.sleep(0.2)
        listed = self.call("sessions")
        self.assertEqual([s["name"] for s in listed["sessions"]], ["b"])
        self.assertEqual([c["name"] for c in listed["crashed"]], ["a"])
        self.assertEqual(self.files_of("a"), [])
        self.assertNotIn("crashed", self.call("sessions"))

    def test_stale_files(self):
        os.mkdir(self.sessions, 0o700)
        path = os.path.join(self.sessions, "a.sock")
        with socket.socket(socket.AF_UNIX) as s:
            s.bind(path)
        self.refused("no_session", "run", {"session": "a", "frames": 1})
        self.assertEqual(self.files_of("a"), [])
        with socket.socket(socket.AF_UNIX) as s:
            s.bind(path)
        for name in ("a.lock", "a.log"):
            pathlib.Path(self.sessions, name).write_text("")
        self.open("a")
        self.assertEqual(self.frame("a"), 0)

    def test_a_session_holds_nothing_of_its_opener(self):
        """A pipe the caller of open waits on, or a lock it holds, is not kept open."""
        read, write = os.pipe()
        soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
        resource.setrlimit(resource.RLIMIT_NOFILE, (hard, hard))
        self.addCleanup(resource.setrlimit, resource.RLIMIT_NOFILE, (soft, hard))
        high = os.dup2(write, 2000)
        subprocess.run([PROGRAM, "open", json.dumps(dict(self.CONSOLE, session="a"))],
                       cwd=self.dir, pass_fds=(write, high), capture_output=True, timeout=60,
                       env=dict(os.environ, BLOODMELON_DIR=self.sessions))
        os.close(write)
        os.close(high)
        self.assertTrue(select.select([read], [], [], 5)[0], "the session holds the pipe")
        self.assertEqual(os.read(read, 1), b"")
        os.close(read)

    def test_sigterm_ends_a_session(self):
        pid = self.open("a")["pid"]
        os.kill(pid, signal.SIGTERM)
        until = time.monotonic() + 10
        while processes(self.sessions) and time.monotonic() < until:
            time.sleep(0.01)
        self.assertEqual(processes(self.sessions), [])
        self.assertEqual(self.files_of("a"), [])

    def test_idle_time_ends_a_session_and_costs_no_processor(self):
        pid = self.open("a", idle=2)["pid"]

        def ticks():
            with open(f"/proc/{pid}/stat") as f:
                fields = f.read().rsplit(") ", 1)[1].split()
            return int(fields[11]) + int(fields[12])

        before = ticks()
        time.sleep(1.0)
        self.assertLessEqual(ticks() - before, 1)
        time.sleep(1.8)
        self.assertEqual(processes(self.sessions), [])
        self.assertEqual(self.files_of("a"), [])

    def test_an_unwritable_directory(self):
        closed = os.path.join(self.dir, "closed")
        os.mkdir(closed, 0o500)
        self.sessions = os.path.join(closed, "s")
        self.refused("no_dir", "open", dict(self.CONSOLE, session="a"))
        self.sessions = os.path.join(self.dir, "open-to-all")
        os.mkdir(self.sessions)
        os.chmod(self.sessions, 0o755)
        self.refused("no_dir", "open", dict(self.CONSOLE, session="a"))
        self.sessions = os.path.join(self.dir, "s")
        self.open("a")
        self.refused("io", "save", {"session": "a", "file": os.path.join(closed, "a.mln")})
        self.refused("io", "run", {"session": "a", "frames": 1,
                                   "keep": os.path.join(closed, "a.json")})
        os.chmod(closed, 0o700)
        self.assertEqual(os.listdir(closed), [])

    def test_a_full_disk(self):
        def no_room():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (1 << 20, 1 << 20))

        self.call("open", dict(self.CONSOLE, session="a"), preexec=no_room)
        before = sorted(os.listdir(self.dir))
        self.refused("io", "save", {"session": "a", "file": "a.mln"})
        self.refused("io", "save", {"session": "a", "file": "state.mln", "replace": True})
        self.assertEqual(sorted(os.listdir(self.dir)), before)
        self.assertEqual(os.path.getsize(os.path.join(self.dir, "state.mln")),
                         os.path.getsize(os.path.join(FILES, "state.mln")))
        self.assertEqual(self.frame("a"), 0)

    def dead(self, pid):
        os.kill(pid, signal.SIGKILL)
        self.assertTrue(wait_for(lambda: not alive(pid)))

    def test_sessions_lists_only_sessions_that_answer(self):
        opening, other = Holder(self.sessions, "a"), Holder(self.sessions, "b")
        opening.listen()
        other.listen()
        client = subprocess.Popen([PROGRAM, "sessions"], stdout=subprocess.PIPE,
                                  env=dict(os.environ, BLOODMELON_DIR=self.sessions))
        opening.answer({"ok": False, "error": {"code": "no_session", "message": "m", "next": "n"}})
        other.answer({"ok": False, "error": {"code": "version", "message": "old", "next": "n"}})
        self.assertEqual(self.finish(client),
                         (0, {"ok": True, "sessions": [], "unreachable": [{"name": "b", "why": "old"}]}))
        opening.leave()
        other.leave()

    def test_an_open_dropped_without_an_answer_is_sent_again(self):
        """As when the open of another caller, sent first, fails. Until then the name is the
        other's, and so is its log."""
        holder = Holder(self.sessions, "a")
        client = self.start("open", dict(self.CONSOLE, session="a"))
        time.sleep(0.2)
        had_log = os.path.exists(os.path.join(self.sessions, "a.log"))
        holder.listen()
        holder.answer(None)
        holder.leave()
        code, answer = self.finish(client)
        self.assertEqual((code, answer["session"]), (0, "a"), answer)
        self.assertFalse(had_log, "the log was opened without the lock")

    def test_open_and_branch_say_why_the_session_they_replace_ended(self):
        self.dead(self.open("a")["pid"])
        opened = self.open("a")
        self.assertIn("it wrote nothing: it was killed", opened["replaced"])
        self.dead(self.open("b")["pid"])
        pathlib.Path(self.sessions, "b.log").write_text("the old crash")
        made = self.call("branch", {"session": "a", "as": "b"})
        self.assertIn("the old crash", made["replaced"])
        self.assertNotIn("replaced", self.call("branch", {"session": "a", "as": "c"}))
        # what the session itself replaced is no part of its branch's answer
        taken = json.loads(self.raw("branch", {"session": "a", "as": "b"}).stdout)
        self.assertEqual((taken["error"]["code"], list(taken)), ("session_exists", ["ok", "error"]))
        self.dead(made["pid"])
        crashed = self.call("sessions")["crashed"]
        self.assertNotIn("the old crash", crashed[0]["why"])

    def test_a_failed_branch_leaves_nothing(self):
        self.open("a")
        # a directory that is not empty is not removed as a stale socket
        os.makedirs(os.path.join(self.sessions, "b.sock", "x"))
        self.refused("no_socket", "branch", {"session": "a", "as": "b"})
        self.assertEqual(self.files_of("b"), ["b.sock"])
        self.assertNotIn("crashed", self.call("sessions"))

    def test_a_failed_open_preserves_the_previous_diagnosis(self):
        os.makedirs(os.path.join(self.sessions, "fresh.sock", "x"), mode=0o700)
        os.chmod(self.sessions, 0o700)
        self.refused("no_socket", "open", dict(self.CONSOLE, session="fresh"))
        self.assertEqual(self.files_of("fresh"), ["fresh.sock"])
        self.dead(self.open("a")["pid"])
        pathlib.Path(self.sessions, "a.sock").unlink(missing_ok=True)
        os.makedirs(os.path.join(self.sessions, "a.sock", "x"))
        old = pathlib.Path(self.sessions, "a.log")
        old.write_text("previous diagnosis")
        self.refused("no_socket", "open", dict(self.CONSOLE, session="a"))
        self.assertEqual(old.read_text(), "previous diagnosis")
        os.removedirs(os.path.join(self.sessions, "a.sock", "x"))
        self.assertIn("previous diagnosis", self.open("a")["replaced"])

    def test_keep_rejects_a_missing_directory_before_advancing(self):
        self.open("a")
        self.refused("io", "run", {"session": "a", "frames": 5, "keep": "missing/k.json"})
        self.assertEqual(self.frame("a"), 0)

    def test_a_failed_write_reports_the_position_reached(self):
        def no_room():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (2048, 2048))

        self.call("open", dict(self.CONSOLE, session="a"), preexec=no_room)
        big = {f"t{i}": "0x02000000@hex:256" for i in range(120)}
        for before, kwargs in enumerate(({"keep": "new.json"}, {})):
            result = self.raw("run", dict(session="a", frames=1, trace=big, **kwargs))
            answer = json.loads(result.stdout)
            self.assertEqual((result.returncode, answer["error"]["code"]), (1, "io"))
            self.assertEqual((answer["session"], answer["session_frame"], answer["at"],
                              answer["frames"]), ("a", before, before + 1, 1))
            self.assertEqual(self.frame("a"), before + 1)
            self.assertNotIn("kept_in", answer)
        self.assertFalse(pathlib.Path(self.dir, "new.json").exists())

    def test_a_variant_cannot_write_into_its_parents_crash_log(self):
        self.open("a")
        result = self.raw("batch", {"session": "a", "frames": 1,
                                    "variants": [{"stream": "game.nds"}]})
        self.assertEqual(result.returncode, 1)
        self.assertEqual(pathlib.Path(self.sessions, "a.log").read_text(), "")
        self.assertEqual(self.frame("a"), 0)

    def test_one_bad_lock_leaves_the_other_sessions_visible(self):
        self.open("a")
        pathlib.Path(self.sessions, "rogue.lock").mkdir()
        answer = self.call("sessions")
        self.assertEqual([s["name"] for s in answer["sessions"]], ["a"])
        self.assertIn("rogue", json.dumps(answer["unreachable"]))

    def test_sessions_pages_do_not_consume_crash_reports_from_the_next_page(self):
        self.open("live")
        names = [f"past{i:03}" for i in range(100)]
        for name in names:
            pathlib.Path(self.sessions, name + ".lock").touch()
            pathlib.Path(self.sessions, name + ".log").write_text("x" * 600)
        got, request = [], {}
        for _ in range(6):
            page = self.raw("sessions", request)
            self.assertEqual(page.returncode, 0)
            self.assertLessEqual(len(page.stdout.rstrip()), 48000)
            result = json.loads(page.stdout)
            got.extend(r["name"] for r in result["crashed"])
            if "next" not in result:
                break
            self.assertTrue(result["cut"])
            self.assertTrue(pathlib.Path(self.sessions, names[len(got)] + ".log").exists())
            request = result["next"]
        self.assertEqual(got, names)
        self.assertNotIn("crashed", self.call("sessions"))

    def test_sessions_can_continue_after_a_crash_was_removed(self):
        self.dead(self.open("a")["pid"])
        self.open("b")
        first = self.call("sessions", {"limit": 1})
        self.assertEqual(first["crashed"][0]["name"], "a")
        self.assertEqual(first["sessions"], [])
        last = self.call("sessions", first["next"])
        self.assertEqual([s["name"] for s in last["sessions"]], ["b"])
        self.assertNotIn("next", last)

    def test_a_connection_that_came_before_the_idle_time_is_answered(self):
        self.open("a", idle=1)
        with socket.socket(socket.AF_UNIX) as s:
            s.settimeout(20)
            s.connect(os.path.join(self.sessions, "a.sock"))
            time.sleep(1.2)
            s.sendall(b'{"protocol":1,"cwd":"",')
            time.sleep(0.1)
            s.sendall(b'"op":"status","args":{}}\n')
            self.assertEqual(json.loads(s.makefile().readline())["name"], "a")

    def test_a_variant_holds_nothing_and_dies_with_its_session(self):
        pid = self.open("a")["pid"]
        client = self.start("batch", {"session": "a", "frames": LONG, "variants": [{}]})
        child = wait_for(lambda: children(pid))[0]
        wait_for(lambda: not session_descriptors(child), timeout=2)
        self.assertEqual(session_descriptors(child), [])
        self.dead(pid)
        self.assertTrue(wait_for(lambda: not alive(child)))
        self.finish(client)

    def test_a_save_holds_nothing_and_dies_with_its_session(self):
        pid = self.open("a")["pid"]
        for attempt in range(20):
            file = pathlib.Path(self.dir, f"save{attempt}.mln")
            client = self.start("save", {"session": "a", "file": str(file)})
            found = wait_for(lambda: children(pid) or client.poll() is not None)
            if found is not True:
                child = found[0]
                # A STOP immediately after CONT can arrive before the child
                # runs even one instruction. Let it drop the inherited handles
                # before stopping it. Check them again while it is stopped.
                wait_for(lambda: not session_descriptors(child) or file.exists() or not alive(child),
                         timeout=2)
                try:
                    stop(child)
                    if alive(child) and not file.exists():
                        break
                    if alive(child):
                        os.kill(child, signal.SIGCONT)
                except ProcessLookupError:
                    pass  # The complete save won the race. Try a new one.
            self.finish(client)
        else:
            self.fail("no save was stopped before its end")
        try:
            self.assertEqual(session_descriptors(child), [])
            self.dead(pid)
            if alive(child):
                os.kill(child, signal.SIGCONT)
            self.assertTrue(wait_for(lambda: not alive(child)))
            self.assertFalse(file.exists(), "the save went on")
            code, answer = self.finish(client)
            self.assertEqual(answer["error"]["code"], "session_crashed")
        finally:
            if alive(child):
                os.kill(child, signal.SIGKILL)

    def test_pokes_are_ordered_and_roll_back_as_one(self):
        self.open("a", pictures=True)
        read = {"session": "a", "frames": 0, "at_load": {
            "ptr": "0x02000100@u32", "value": "0x02000210@u32", "palette": "0x05000000@u16"}}
        before = self.call("run", read)["at_load"]
        writes = [{"at": 0, "addr": "0x02000100@u32", "value": 0x02000210},
                  {"at": 0, "addr": "[0x02000100]@u32", "value": 0x2211},
                  {"at": 0, "addr": "0x02000211@u8", "op": "or", "value": 8},
                  {"at": 0, "addr": "0x05000000@u16", "value": 0x5678}]
        fail = {"at": 0, "addr": "0x04000000@u8", "value": 0}
        result = self.refused("poke_failed", "run", {"session": "a", "frames": 1, "pokes": writes+[fail]})
        self.assertIn("pokes[4]", result["message"])
        self.assertEqual(self.call("run", read)["at_load"], before)
        self.assertEqual(self.frame("a"), 0)
        self.call("run", {"session": "a", "frames": 1, "pokes": writes})
        after = self.call("run", read)["at_load"]
        self.assertEqual((after["ptr"], after["value"], after["palette"]), (0x02000210, 0x2a11, 0x5678))

    def test_a_poke_that_cannot_be_made_leaves_the_frame_unwritten(self):
        self.open("a")
        self.call("run", {"session": "a", "frames": 2})
        read = {"session": "a", "frames": 0, "at_load": {"n": COUNT}}
        before = self.call("run", read)["at_load"]
        good = {"at": 0, "addr": COUNT, "value": 0x12345678}
        for bad in ({"at": 0, "addr": "0x08000000@u32", "value": 1},
                    {"at": 0, "addr": "0x04000000@u32", "op": "or", "value": 1}):
            self.refused("poke_failed", "run", {"session": "a", "frames": 1, "pokes": [good, bad]})
            self.assertEqual(self.call("run", read)["at_load"], before)
        self.assertNotIn("broken", self.status("a"))
        self.call("run", {"session": "a", "frames": 1})

    def test_back_mends_a_session_broken_inside_a_frame(self):
        self.open("a")
        self.call("point", {"session": "a", "name": "p"})
        self.refused("unsupported", "run", {"session": "a", "frames": 3, "pokes": GBA_MODE})
        self.refused("session_broken", "run", {"session": "a", "frames": 1})
        self.call("back", {"session": "a", "point": "p"})
        self.call("run", {"session": "a", "frames": 1})

    def test_a_run_of_no_frames_is_kept_and_read(self):
        self.open("a")
        last = self.call("run", {"session": "a", "frames": 3, "hashes": True})["hashes"][-1]
        walk = {"w": {"array": "0x02000000", "stride": 4, "count": 3, "fields": {"x": "0@u32"}}}
        answer = self.call("run", {"session": "a", "frames": 0, "hashes": True, "keep": "z.json",
                                   "trace": {"n": COUNT}, "walks": walk})
        self.assertEqual(answer["hashes"], [last])
        rows = self.call("query", {"run": "z.json"})
        self.assertEqual((rows["total"], rows["rows"][0][0]), (1, 0))
        self.assertEqual(self.call("query", {"run": "z.json", "source": "walk:w"})["total"], 3)
        e = self.refused("bad_request", "run",
                         {"session": "a", "frames": 0, "until": [COUNT, "!=", 0]})
        self.assertIn("until", e["message"])

    def test_every_cut_list_keeps_the_whole_run(self):
        self.open("a")
        self.call("point", {"session": "a", "name": "p"})
        hex_reads = {f"t{i}": "0x02000000@hex:256" for i in range(120)}
        for mark, args in (
                ("more_hashes", {"frames": 105, "hashes": True}),
                ("lag_count", {"frames": 105, "pokes": NO_KEY_READS}),
                ("more_writers", {"frames": 1, "pokes": MANY_WRITERS, "max_hits": 1,
                                  "watches": [{"name": "w", "addr": "0x02000000", "len": 4}]}),
                ("cut", {"frames": 1, "trace": hex_reads})):
            self.call("back", {"session": "a", "point": "p"})
            answer = self.call("run", dict(args, session="a"))
            self.assertIn(f'"{mark}"', json.dumps(answer))
            self.assertIn("kept_in", answer, mark)
            if mark == "more_hashes":
                self.assertIn("query", answer[mark])
                page = self.call("query", {"run": answer["kept_in"], "source": "hashes", "offset": 104})
                self.assertEqual(page["total"], 105)
                self.assertEqual(page["rows"][0][0], 104)
        self.assertEqual((answer["session"], answer["session_frame"], answer["at"]), ("a", 0, 1))

    def test_a_cut_answer_keeps_what_says_what_happened(self):
        big = {f"t{i}": "0x02000000@hex:256" for i in range(120)}
        done = self.raw("run", dict(self.CONSOLE, at_load=big, expect=[[COUNT, "==", 0]]))
        answer = json.loads(done.stdout)
        self.assertEqual((done.returncode, answer["ok"], answer["cut"]), (1, False, True))
        self.assertEqual(answer["error"]["code"], "expect_failed")
        opened = self.open("a", at_load=big)
        self.assertEqual((opened["session"], opened["cut"]), ("a", True))
        self.assertEqual(opened["pid"], self.status("a")["pid"])
        broken = self.raw("run", {"session": "a", "frames": 1, "at_load": big, "pokes": GBA_MODE})
        self.assertIn("broken", json.loads(broken.stdout))
        self.dead(opened["pid"])
        self.assertIn("replaced", self.open("a", at_load=big))

    def test_breaks_and_watches_end_with_their_run(self):
        self.open("a")
        # as many breaks as a CPU holds
        many = [{"name": f"b{i}", "pc": f"0x{0x01000000 + 4 * i:08X}"} for i in range(128)]
        self.call("run", {"session": "a", "frames": 1, "breaks": many,
                          "watches": [{"name": "w", "addr": "0x02000000", "len": 4}]})
        answer = self.call("run", {"session": "a", "frames": 1,
                                   "breaks": [{"name": "loop", "pc": "0x02000814"}],
                                   "watches": [{"name": "w", "addr": "0x02300000", "len": 4}]})
        self.assertGreater(answer["breaks"]["loop"]["hits"], 0)
        self.assertEqual(answer["watches"]["w"]["writes"], 0)

    def test_a_run_after_a_stopped_one_runs_its_frames(self):
        self.open("a")
        long = self.start("run", {"session": "a", "frames": LONG})
        self.wait_until_busy("a")
        self.call("stop", {"session": "a"})
        self.finish(long)
        self.assertEqual(self.call("run", {"session": "a", "frames": 3})["frames"], 3)

    def test_a_branch_takes_the_idle_time_it_is_given(self):
        self.open("a", idle=600)
        self.call("branch", {"session": "a", "as": "b"})
        self.call("branch", {"session": "a", "as": "c", "idle": 500})
        self.assertEqual([self.status(n)["idle_limit_s"] for n in "bc"], [600, 500])

    def test_a_request_over_the_limit_is_refused(self):
        self.open("a")
        request = b'{"protocol":1,"cwd":"","op":"status","args":{}}'
        with socket.socket(socket.AF_UNIX) as s:
            s.settimeout(30)
            s.connect(os.path.join(self.sessions, "a.sock"))
            s.sendall(request + b" " * (0x1000000 - len(request)) + b"\n")
            answer = json.loads(s.makefile().readline())
        self.assertEqual(answer["error"]["code"], "bad_request")

    def test_a_session_whose_opener_is_gone_ends(self):
        """As when another process of the name has answered it."""
        os.mkdir(self.sessions, 0o700)
        done = command(self.sessions, "serve", self.sessions, "a", "0", cwd=self.dir, timeout=5)
        self.assertEqual((done.returncode, self.files_of("a")), (0, []))

    def test_the_lock_of_a_removed_file_is_no_lock(self):
        """The session before may remove its lock file after the next process opened it."""
        os.mkdir(self.sessions, 0o700)
        path = os.path.join(self.sessions, "a.lock")
        with open(path, "w") as old:
            # the kernel holds others in their open of the file until the lease ends
            fcntl.fcntl(old, fcntl.F_SETSIG, signal.SIGURG)
            fcntl.fcntl(old, fcntl.F_SETLEASE, fcntl.F_WRLCK)
            server = subprocess.Popen([PROGRAM, "serve", self.sessions, "a", str(os.getpid())])
            self.assertTrue(wait_for(lambda: fcntl.fcntl(old, fcntl.F_GETLEASE) == fcntl.F_UNLCK))
            os.unlink(path)
            other = Holder(self.sessions, "a")
        self.assertEqual(server.wait(timeout=5), 0)
        other.leave()


class Batch(Case):
    VARIANTS = [
        {"name": "idle"},
        {"name": "a", "inputs": [{"at": 1, "for": 2, "keys": ["A"]}]},
        {"name": "b", "inputs": [{"at": 0, "keys": ["B"]}]},
        {"name": "zero", "pokes": [{"at": 2, "addr": COUNT, "value": 0}]},
        {"name": "big", "pokes": [{"at": 0, "addr": COUNT, "value": 1 << 30}]},
        {"name": "short", "frames": 2},
        {"name": "until", "until": [KEYS, "==", 1015], "inputs": [{"at": 3, "keys": ["START"]}]},
        {"name": "pen", "inputs": [{"at": 0, "for": 6, "touch": [9, 9]}]},
    ]
    ASKED = {"frames": 6, "trace": {"n": COUNT, "k": KEYS, "p": PEN}, "hashes": True}

    def test_eight_variants_equal_eight_runs(self):
        args = dict(self.CONSOLE, **self.ASKED)
        answer = self.call("batch", dict(args, variants=self.VARIANTS, processes=3))
        self.assertEqual([v["name"] for v in answer["variants"]],
                         [v["name"] for v in self.VARIANTS])
        for variant, result in zip(self.VARIANTS, answer["variants"]):
            single = dict(args, **{k: v for k, v in variant.items() if k != "name"})
            self.assertEqual(result["result"], self.call("run", single), variant["name"])
        results = [v["result"] for v in answer["variants"]]
        self.assertEqual(results[6]["stopped"], "until")
        self.assertEqual(len({json.dumps(r["hashes"]) for r in results}), 8)
        table = answer["table"]
        self.assertEqual(table["fields"],
                         ["name", "frames", "stopped", "trace.n", "trace.k", "trace.p"])
        for row, variant, result in zip(table["rows"], self.VARIANTS, results):
            self.assertEqual(row, [variant["name"], result["frames"], result["stopped"],
                                   *[self.last(result, n) for n in "nkp"]])

    def test_from_a_session_and_its_point(self):
        self.open("a")
        self.call("run", {"session": "a", "frames": 2})
        self.call("point", {"session": "a", "name": "p"})
        self.call("run", {"session": "a", "frames": 3})
        asked = {"frames": 3, "trace": {"n": COUNT}}
        at_point = self.call("batch", dict(asked, session="a", point="p",
                                           variants=[{}, {"frames": 1}]))
        here = self.call("batch", dict(asked, session="a", variants=[{}]))
        # the batch did not move the session
        self.assertEqual(self.frame("a"), 5)
        now = self.call("run", dict(asked, session="a"))
        self.call("back", {"session": "a", "point": "p"})
        then = self.call("run", dict(asked, session="a"))
        self.assertEqual(at_point["variants"][0]["result"]["trace"], then["trace"])
        self.assertEqual(here["variants"][0]["result"]["trace"], now["trace"])
        self.assertEqual(at_point["table"]["rows"][1][:2], ["1", 1])

    def test_one_failure_keeps_the_others(self):
        done = self.raw("batch", dict(self.CONSOLE, frames=2, table=["frames", "error.code"],
                                      variants=[{"name": "ok", "keep": "ok.json"},
                                                {"name": "no", "expect": [[COUNT, "==", 0]]},
                                                {"name": "typo", "frams": 1},
                                                {"name": "gone", "state": "none.mln"}]))
        self.assertEqual(done.returncode, 1)
        answer = json.loads(done.stdout)
        self.assertEqual((answer["ok"], answer["error"]["code"]), (False, "variant_failed"))
        self.assertEqual(answer["table"]["rows"], [
            ["ok", 2, None], ["no", 0, "expect_failed"],
            ["typo", None, "bad_request"], ["gone", None, "no_file"]])
        self.assertTrue(os.path.exists(os.path.join(self.dir, "ok.json")))

    def test_recording_keeps_the_last_complete_samples_on_a_partial_frame(self):
        walk = {"array": "0x02000000", "stride": 4, "count": 2, "fields": {"n": "0@u32"}}
        done = self.raw("batch", dict(self.CONSOLE, frames=5, trace={"n": COUNT}, walks={"w": walk},
                                      pokes=[dict(poke, at=2) for poke in GBA_MODE],
                                      table=["frames", "stopped", "error.code", "trace.n", "walks.w"],
                                      variants=[{"name": "plain"}, {"name": "rec", "record": {"file": "b.cap"}}]))
        self.assertEqual(done.returncode, 1)
        answer = json.loads(done.stdout)
        plain, recorded = answer["table"]["rows"]
        self.assertEqual(plain[1:4], [2, "error", "unsupported"])
        self.assertIsInstance(plain[4], int)
        self.assertEqual(plain[5], 2)
        self.assertEqual(recorded[1:], plain[1:])
        last = answer["variants"][1]["result"]
        self.assertEqual(last["trace"]["n"]["changes"][0][0], 1)
        self.assertEqual(last["walks"]["w"]["changes"][0]["frame"], 1)
        self.assertEqual(last["recorded"]["frames"], 3)

    def test_batch_cells_include_last_values_and_total_counts(self):
        args = dict(self.CONSOLE, frames=3, at_load={"first": "0x02000000@hex:2"},
                    trace={"n": COUNT, "keys": KEYS},
                    breaks=[{"name": "key", "pc": "0x02000820", "cpu": 9}],
                    watches=[{"name": "ctr", "addr": "0x02000000", "len": 4}])
        result = self.call("run", dict(args, max_hits=1))
        fields = ["at_load.first", "trace.n", "trace.keys", "breaks.key.hits", "watches.ctr.writes"]
        table = self.call("batch", dict(args, table=fields, variants=[{"max_hits": 1},
                                             {"record": {"file": "full.cap"}}]))["table"]
        expected = [result["at_load"]["first"], result["trace"]["n"]["changes"][-1][2],
                    result["trace"]["keys"]["changes"][-1][2], result["breaks"]["key"]["hits"],
                    result["watches"]["ctr"]["writes"]]
        self.assertGreater(min(expected[-2:]), 1)
        self.assertEqual([r[1:] for r in table["rows"]], [expected, expected])

    def test_the_table_of_a_large_batch_is_whole(self):
        self.open("a")
        many = [{"name": f"variant_{i}", "inputs": [{"at": 0, "keys": ["B"]}]} for i in range(256)]
        trace = {f"number_{i}": KEYS for i in range(6)}
        answer = self.call("batch", {"session": "a", "frames": 1, "trace": trace, "variants": many})
        self.assertEqual([r[0] for r in answer["table"]["rows"]], [v["name"] for v in many])
        shown = len(answer["variants"])
        self.assertTrue(0 < shown < 256)
        self.assertTrue(answer["more_results"].startswith(f"{256 - shown} more;"))

    def test_a_table_that_does_not_fit_counts_its_rows(self):
        self.open("a")
        many = [{"name": f"variant_{i}"} for i in range(256)]
        done = self.raw("batch", {"session": "a", "frames": 1, "variants": many,
                                  "trace": {f"number_{i}": COUNT for i in range(40)}})
        self.assertLessEqual(len(done.stdout), 48001)
        table = json.loads(done.stdout)["table"]
        self.assertTrue(table["more_rows"].startswith(f"{256 - len(table['rows'])} more;"))

    def test_an_answer_fits_beside_a_table_that_does_not(self):
        """A row that is left out takes no room from the variants' answers."""
        self.open("a")
        many = [{"name": f"variant_{i}"} for i in range(16)]
        done = self.raw("batch", {"session": "a", "frames": 1, "variants": many,
                                  "trace": {f"number_{i}": "0x02000000@hex:64" for i in range(40)}})
        answer = json.loads(done.stdout)
        self.assertIn("more_rows", answer["table"])
        self.assertGreater(len(answer["variants"]), 0)

    def test_a_variant_with_its_own_state_leaves_the_batchs_recording(self):
        self.open("a")
        answer = self.call("batch", {"session": "a", "frames": 1, "stream": "none",
                                     "variants": [{"state": "state.mln"}]})
        self.assertTrue(answer["ok"])

    def test_a_variant_with_its_own_files_keeps_the_sessions_save(self):
        pathlib.Path(self.dir, "game.sav").write_bytes(b"\7" * 8192)
        self.call("open", {"session": "a", "rom": "game.nds", "bios": "bios", "save": "game.sav"})
        answer = self.call("batch", {"session": "a", "frames": 1,
                                     "variants": [{"name": "x"}, {"name": "y", "bios": "bios"}]})
        x, y = (v["result"]["id"]["save"] for v in answer["variants"])
        self.assertTrue(x)
        self.assertEqual(x, y)

    def test_mistakes_in_the_batch_itself(self):
        for more in ({"variants": []}, {"variants": [{}], "keep": "a.json"},
                     {"variants": [{"name": "a"}, {"name": "a"}]},
                     {"variants": [{}], "processes": 99}, {"variants": [{}], "table": ["x"]},
                     {"variants": [{}], "point": "p"}):
            self.refused("bad_request", "batch", dict(self.CONSOLE, **more))
        for path in ("trace.", "breaks..hits", "trace.nope", "watches.n.writes"):
            self.refused("bad_request", "batch",
                         dict(self.CONSOLE, frames=1, trace={"n": COUNT}, variants=[{}], table=[path]))
        # a name that one variant has is enough
        table = self.call("batch", dict(self.CONSOLE, frames=1, table=["trace.n"],
                                        variants=[{}, {"trace": {"n": COUNT}}]))["table"]
        self.assertEqual([row[1] is None for row in table["rows"]], [True, False])

    def test_two_variants_cannot_keep_one_file(self):
        done = self.raw("batch", dict(self.CONSOLE, frames=1, variants=[
            {"keep": "a.json"}, {"keep": "a.json"}]))
        answer = json.loads(done.stdout)
        self.assertIn("also another variant's",
                      answer["variants"][1]["result"]["error"]["message"])

    def test_stop_ends_a_batch(self):
        self.open("a")
        client = self.start("batch", {"session": "a", "frames": LONG, "processes": 2,
                                      "variants": [{}, {}, {}]})
        self.wait_until_busy("a")
        self.call("stop", {"session": "a"})
        code, answer = self.finish(client)
        self.assertEqual((code, answer["stopped"]), (1, True))
        self.assertEqual([v["result"]["error"]["code"] for v in answer["variants"]],
                         ["stopped"] * 3)


class Breaks(Case):
    """ARM9's loop stores its count at 0x0200081C, the ARM7's stores the X and Y keys at
    0x02380014."""

    STORE9 = {"name": "nine", "pc": "0x0200081C"}
    STORE7 = {"name": "seven", "pc": "0x02380014", "cpu": 7}

    def hashes(self, *breaks):
        return self.call("run", dict(self.CONSOLE, frames=3, hashes=True,
                                     breaks=list(breaks)))["hashes"]

    def test_only_a_write_changes_the_run_and_it_takes_no_time(self):
        plain = self.hashes()
        looking = dict(self.STORE9, capture={"n": "[r0]"}, when=["r1", "&", 1])
        self.assertEqual(self.hashes(looking, self.STORE7), plain)
        same = [{"reg": "r1", "value": "r1"}, {"addr": COUNT, "value": COUNT}]
        self.assertEqual(self.hashes(dict(self.STORE9, write=same),
                                     dict(self.STORE7, write={"reg": "r1", "value": "r1"})),
                         plain)
        self.assertNotEqual(self.hashes(dict(self.STORE9, write={"reg": "r1", "value": 0})),
                            plain)

    def test_a_write_requires_every_condition_at_the_hit(self):
        def run(conditions):
            return {"rom": "game.nds", "bios": "bios", "frames": 1,
                    "breaks": [dict(self.STORE9, when=conditions,
                                    write={"addr": "0x02000100@u32", "value": "r1"})],
                    "trace": {"written": "0x02000100@u32"}}

        # r1 is the next count and memory holds the preceding one.
        answer = self.call("run", run([["r1", ">=", 5], [COUNT, "<", 5]]))
        self.assertEqual(answer["breaks"]["nine"]["written"], 1)
        self.assertEqual(self.last(answer, "written"), 5)
        for invalid in ([], [["r1", "==", 1], []]):
            error = self.refused("bad_request", "run", run(invalid))
            self.assertIn("breaks[0].when", error["message"])

    def test_a_write_reaches_both_cpus_and_no_watch_counts_it(self):
        spare = "0x02000100@u32"
        answer = self.call("run", dict(
            self.CONSOLE, frames=2, breaks=[
                dict(self.STORE9, write={"addr": spare, "value": 77}),
                dict(self.STORE7, write={"reg": "r1", "value": 0x55})],
            pokes=[{"at": 1, "addr": "0x02000104@u32", "value": 1}],
            watches=[{"name": "spare", "addr": "0x02000100", "len": 8}],
            trace={"seen": {"at": spare, "cpu": 7}, "pen": PEN}))
        self.assertEqual(self.last(answer, "seen"), 77)
        self.assertEqual(self.last(answer, "pen"), 0x55)
        self.assertEqual(answer["watches"]["spare"]["writes"], 0)

    def test_hits_and_writes_of_both_cpus_are_numbered_once(self):
        self.call("run", dict(
            self.CONSOLE, frames=2, max_hits=1000000, keep="a.json",
            breaks=[self.STORE9, self.STORE7],
            watches=[{"name": "count", "addr": "0x02000000", "len": 4}]))
        kept = json.loads(pathlib.Path(self.dir, "a.json").read_text())
        nine = [r["seq"] for r in kept["breaks"]["nine"]["rows"]]
        seven = [r["seq"] for r in kept["breaks"]["seven"]["rows"]]
        writes = [r["seq"] for r in kept["watches"]["count"]["rows"]]
        every = nine + seven + writes
        self.assertEqual(sorted(every), list(range(len(every))))
        # the write of a hit's instruction comes right after the hit
        self.assertEqual(writes, [n + 1 for n in nine[:len(writes)]])
        self.assertTrue(min(nine) < seven[1] < max(nine))

    def test_every_run_says_the_consoles_frame(self):
        def at(**args):
            return self.call("run", args)["console_frame"]

        # the savestate was saved after 3 frames of a console that booted
        self.assertEqual(at(rom="game.nds", bios="bios", frames=1), 0)
        self.assertEqual(at(**self.CONSOLE, frames=2), 3)
        self.open("a")
        self.assertEqual(at(session="a", frames=2), 3)
        self.call("point", {"session": "a", "name": "p"})
        self.assertEqual(at(session="a", frames=4), 5)
        self.call("back", {"session": "a", "point": "p"})
        self.assertEqual(at(session="a", frames=0), 5)


class Recording(Case):
    """`run` with `record`, read back with `inspect`."""

    @unittest.skipUnless(os.environ.get("BLOODMELON_REFCORE"), "needs refcore with hooks")
    def test_a_different_last_frame_marker_is_not_an_extra_partial_frame(self):
        ref = os.path.abspath(os.environ["BLOODMELON_REFCORE"])
        subprocess.run([ref, "run", "--rom", "game.nds", "--frames", "2",
                        "--stream", "ref.stream", "--hash", "all,insns", "--out", "ref.tsv"],
                       cwd=self.dir, check=True, capture_output=True, timeout=30)
        request = {"rom": "game.nds", "bios": "bios", "frames": 2, "stream": "ref.stream"}
        self.call("run", dict(request, record={"file": "clean.cap"}))
        path = pathlib.Path(self.dir, "ref.stream")
        with path.open("r+b") as stream:
            self.assertEqual(stream.read(8), b"RCSTRM01")
            size, = struct.unpack("<I", stream.read(4))
            stream.seek(-size, os.SEEK_END)
            self.assertEqual(stream.read(1), b"\x01")  # K_FRAME
            stream.seek(-1, os.SEEK_END)
            changed = stream.read(1)[0] ^ 1
            stream.seek(-1, os.SEEK_END)
            stream.write(bytes([changed]))
        failed = self.raw("run", dict(request, record={"file": "bad.cap"}))
        result = json.loads(failed.stdout)
        self.assertEqual((failed.returncode, result["error"]["code"]), (1, "left_recording"))
        self.assertEqual(result["frames"], 2)
        info = self.inspect("info", "bad.cap")
        self.assertEqual((info["frames"], info["first_frame"], info["last_frame"]), (2, 1, 2))
        self.assertIn("left_recording", info["error"])
        self.assertNotIn("not finished", info["error"])

    RECORD = {"file": "run.cap"}
    # a number in a table that could not be read
    NULL = 1 << 32
    # The ARM9's break is hit once in 8192 rounds of its loop, the ARM7's once in 64.
    ASKED = {
        "frames": 9, "from": 2, "hashes": True,
        "inputs": [{"at": 3, "for": 2, "keys": ["A"], "touch": [10, 20]}],
        "trace": {"n": COUNT, "low": "0x02000000@s8", "text": "0x02000200@hex:4",
                  "nowhere": "[0x02000100]@u8", "sum": "[0x02000000]+4"},
        "walks": {"words": {"array": "0x02000000", "stride": 4, "count": 3,
                            "fields": {"x": "0@u32", "h": "0@hex:2"}},
                  "none": {"list": "[0x02000100]", "next": 0, "fields": {"x": "0@u8"}}},
        "breaks": [{"name": "nine", "pc": "0x0200081C", "when": ["r1", "!&", 0x1FFF],
                    "capture": {"held": "[r0]", "both": "r1"}},
                   {"name": "seven", "pc": "0x02380014", "cpu": 7, "when": [COUNT, "!&", 0x3F],
                    "capture": {"text": "r2@hex:2", "both": "r1", "lost": "[r1]@u8"}}],
        "watches": [{"name": "flash", "addr": "0x02000200", "len": 1, "cpu": 7}],
    }

    def inspect(self, *words):
        return self.call("inspect", {"command": [str(w) for w in words]})["result"]

    def rows(self, table):
        """Every row of a table of run.cap."""
        found, more = [], []
        while True:
            answer = self.inspect("rows", "run.cap", table, "--limit", 80, *more)
            found += answer["rows"]
            if not answer["cut"]:
                return found
            more = answer["next"].split()

    def recorded(self, **args):
        return self.call("run", dict(self.CONSOLE, record=self.RECORD, **args))["recorded"]

    def test_a_long_input_schedule_leaves_every_query_readable(self):
        inputs = [{"at": i, "keys": ["A"]} for i in range(1600)]
        reported = self.recorded(frames=len(inputs), inputs=inputs,
                                 until=["0x02000000@u32", ">", 0])
        self.assertEqual(reported["frames"], 1)
        info = self.inspect("info", "run.cap")
        identity = info["capture"]
        self.assertNotIn("options", identity)
        self.assertEqual(self.inspect("verify", "run.cap")["capture"], identity)
        diff = self.inspect("diff", "run.cap", "run.cap")
        self.assertTrue(diff["same"])
        self.assertEqual((diff["capture"], diff["other"]), (identity, identity))
        chunks, more = [], []
        for _ in range(32):
            page = self.inspect("options", "run.cap", *more)
            self.assertEqual(page["capture"], identity)
            self.assertEqual(page["from"], len("".join(chunks).encode()))
            chunks.append(page["text"])
            if not page["cut"]:
                break
            more = page["next"].split()
        self.assertGreater(len(chunks), 1)
        stored = "".join(chunks).encode()
        self.assertEqual(len(stored), identity["options_bytes"])
        self.assertEqual(hashlib.sha256(stored).hexdigest(), identity["options_sha256"])
        self.assertEqual(json.loads(stored)["inputs"], inputs)
        self.refused("capture", "inspect", {"command": [
            "options", "run.cap", "--from", str(len(stored) + 1)]})

    def test_the_file_holds_what_a_kept_run_holds(self):
        request = dict(self.CONSOLE, **self.ASKED)
        self.call("run", dict(request, keep="a.json", max_hits=1000000))
        kept = json.loads(pathlib.Path(self.dir, "a.json").read_text())
        answer = self.call("run", dict(request, record=self.RECORD))
        self.assertEqual(answer["recorded"], {
            "file": "run.cap", "frames": 7, "complete": True,
            "bytes": os.path.getsize(os.path.join(self.dir, "run.cap"))})
        first = kept["console_frame"] + 3
        info = self.inspect("info", "run.cap")
        self.assertEqual([info[k] for k in ("frames", "first_frame", "error", "pictures")],
                         [7, first, "", False])
        self.assertEqual([info["capture"][k] for k in ("build", "rom", "state")],
                         [kept["id"][k] for k in ("build", "rom", "state")])
        numbers = {first + n: (n + 2, clock) for n, clock in enumerate(kept["clocks"])}

        def number(v, size=4):
            return self.NULL if v is None else v & ((1 << 8 * size) - 1)

        def text(v):
            return v or ""

        want = []
        for n, (name, b) in enumerate(kept["breaks"].items()):
            for r in b["rows"]:
                row = {"break": n, "i": r["seq"], "ran": int(r["ran"]), "cpsr": int(r["cpsr"], 16)}
                row.update((f"r{k}", int(v, 16)) for k, v in enumerate(r["r"]))
                row.update(held=number(r.get("held")), both=r["both"], text=text(r.get("text")),
                           lost=self.NULL)
                want.append((r["seq"], r["frame"], b["cpu"], r["clock"], row))
        self.same_rows("hits", want, numbers)
        want = []
        for r in kept["watches"]["flash"]["rows"]:
            self.assertEqual(r["by"], "arm7")
            want.append((r["seq"], r["frame"], 7, r["clock"], {
                "watch": 0, "i": r["seq"], "writer": 1, "pc": int(r["pc"], 16),
                "addr": int(r["addr"], 16), "size": r["size"], "value": r["value"],
                "old": r["old"], "arm9_clock": r["arm9_clock"],
                "arm7_clock": r["arm7_clock"]}))
        self.same_rows("writes", want, numbers)
        self.assertGreater(len(want), 100)

        walked, entries = [], []
        for frame, clock in numbers.values():
            for n, (name, w) in enumerate(kept["walks"].items()):
                s = [s for s in w["changes"] if s["frame"] <= frame][-1]
                walked.append((n, frame, 9, clock, {"walk": n, "count": s["count"], "end": 0,
                                                    "why": 0, "fault": 0}))
                for i, e in enumerate(s["entries"]):
                    entries.append((i, frame, 9, clock, {"i": i, "at": int(e["at"], 16),
                                                         "x": e["x"], "h": e["h"]}))
        self.same_rows("walks", walked, numbers)
        self.same_rows("walk:words", entries, numbers)
        self.assertEqual(self.rows("walk:none"), [])
        self.assertEqual([r["hash"] for r in self.rows("state")], kept["hashes"])
        self.assertEqual([numbers[r["frame"]][0] for r in self.rows("lag")], kept["lag_frames"])

        sizes = {"n": 4, "low": 1, "text": 0, "nowhere": 1, "sum": 4}
        for n, (name, size) in enumerate(sizes.items()):
            changes, seen = kept["trace"][name]["changes"], []
            for r in self.inspect("watch", "run.cap", n)["rows"]:
                value = [c[2] for c in changes if c[0] <= numbers[r["frame"]][0]][-1]
                seen.append(r["address"] if r["present"] else r["path"])
                if value is None:
                    self.assertFalse(r["present"])
                elif size == 0:
                    self.assertEqual(r["hex"], value)
                else:
                    self.assertEqual(r["value"], number(value, size), name)
            self.assertEqual(len(seen), 7)
            self.assertEqual(seen[0], {"n": 0x02000000, "low": 0x02000000, "text": 0x02000200,
                                       "nowhere": [[0x02000100, 0]],
                                       "sum": changes[0][2]}[name])

    def same_rows(self, table, want, numbers):
        """`want` is a list of (order, frame of the run, cpu, clock, columns)."""
        frame_of = {frame: number for number, (frame, _) in numbers.items()}
        self.assertEqual(self.rows(table), [
            {"seq": frame - 2, "frame": frame_of[frame], "cpu": cpu, "clock": clock, **columns}
            for _, frame, cpu, clock, columns in sorted(want, key=lambda w: (w[1], w[0]))])

    def test_a_recorded_run_answers_as_any_other(self):
        request = dict(self.CONSOLE, **self.ASKED)
        plain = self.call("run", request)
        answer = self.call("run", dict(request, record=self.RECORD))
        self.assertEqual(answer["breaks"]["nine"]["hits"], plain["breaks"]["nine"]["hits"])
        for name in ("frames", "from", "console_frame", "stopped", "lag_frames", "id"):
            self.assertEqual(answer[name], plain[name])
        for name in ("nine", "seven"):
            a, b = answer["breaks"][name], plain["breaks"][name]
            self.assertEqual([a[k] for k in ("reached", "skipped_by_when", "hits", "stored")],
                             [b[k] for k in ("reached", "skipped_by_when", "hits", "stored")])
            self.assertEqual({r["frame"] for r in a["rows"]}, {8})
        self.assertEqual(answer["watches"]["flash"]["writers"],
                         plain["watches"]["flash"]["writers"])
        for name in ("n", "nowhere"):
            self.assertEqual(self.last(answer, name), self.last(plain, name))
            self.assertIn("6 more", answer["trace"][name]["more"])
        self.assertEqual(answer["hashes"], plain["hashes"][-1:])

    def test_pictures_and_sound(self):
        """Every frame has the colour and the level of its count, one step up at line 192."""
        pathlib.Path(self.dir, "steps.nds").write_bytes(build_rom(COLOUR9, LEVEL7))
        self.call("run", {"rom": "steps.nds", "bios": "bios", "frames": 5,
                          "record": {"file": "run.cap", "pictures": True, "sound": True}})
        for seq in range(1, 5):
            self.inspect("png", "run.cap", seq, f"{seq}.png")
            top, bottom = self.screens(f"{seq}.png")
            self.assertEqual(top, bytes([seq * 8, 0, 0]) * (256 * 192))
            self.assertEqual(len(set(bottom)), 1)
        self.inspect("wav", "run.cap", "sound.wav")
        pcm = struct.iter_unpack("<hh", pathlib.Path(self.dir, "sound.wav").read_bytes()[44:])
        steps = [(level, len(list(run))) for level, run in itertools.groupby(pcm)]
        self.assertEqual([level for level, _ in steps], [(n * 64, n * 64) for n in range(6)])
        # a frame has 560190 clocks and a sample 1024
        self.assertEqual(sum(n for _, n in steps), 5 * 560190 // 1024)
        self.assertLessEqual({n for _, n in steps[1:5]}, {547, 548})

    def screens(self, name):
        """The pixels of the two screens of a picture `inspect` wrote."""
        data = pathlib.Path(self.dir, name).read_bytes()
        length = struct.unpack_from(">I", data, 33)[0]
        self.assertEqual(data[37:41], b"IDAT")
        lines = zlib.decompress(data[41:41 + length])
        rows = [lines[at + 1:at + 769] for at in range(0, len(lines), 769)]
        return b"".join(rows[:192]), b"".join(rows[192:])

    def test_the_options_in_the_file_record_the_same_again(self):
        self.recorded(**self.ASKED)
        info = self.inspect("info", "run.cap")
        options = json.loads(info["capture"]["options"])
        self.assertNotIn("state", options)
        self.assertNotIn(self.dir, info["capture"]["options"])
        self.call("run", dict(options, **self.CONSOLE,
                              record=dict(options["record"], file="again.cap")))
        self.assertTrue(self.inspect("diff", "run.cap", "again.cap")["same"])

    def test_inputs_lists_the_keys_and_the_pen_of_each_frame(self):
        self.recorded(frames=9, inputs=[
            {"at": 2, "for": 3, "keys": ["Y", "A", "SELECT"], "touch": [10, 191]},
            {"at": 5, "keys": ["A"]}])
        first = self.inspect("info", "run.cap")["first_frame"]
        files = sorted(os.listdir(self.dir))
        held = [([], None)] * 2 + [(["A", "SELECT", "Y"], [10, 191])] * 3 \
            + [(["A"], None)] + [([], None)] * 3
        words = [0xFFF] * 2 + [0xBF0A27FA] * 3 + [0xFFE] + [0xFFF] * 3
        want = [{"seq": n, "frame": first + n, "input": words[n], "keys": keys, "touch": touch}
                for n, (keys, touch) in enumerate(held)]
        answer = self.inspect("inputs", "run.cap")
        self.assertEqual((answer["complete"], answer["error"], answer["cut"]), (True, "", False))
        self.assertEqual(answer["rows"], want)
        self.assertEqual(self.inspect("inputs", "run.cap", "--from", 4, "--to", 6)["rows"],
                         want[4:6])
        self.assertEqual(self.inspect("inputs", "run.cap", "--from", 9)["rows"], [])
        page = self.inspect("inputs", "run.cap", "--changes", "--from", 2, "--limit", 2)
        self.assertEqual((page["rows"], page["cut"], page["next"]),
                         ([want[2], want[5]], True, "--from 6"))
        rest = self.inspect("inputs", "run.cap", "--changes", "--from", 2, "--limit", 2,
                            *page["next"].split())
        self.assertEqual((rest["rows"], rest["cut"]), ([want[6]], False))
        for words, code in [(["--skip", "1"], "bad_request"), (["--limit", "0"], "bad_request"),
                            (["--from", "-1"], "bad_request"), (["--to", "10"], "capture")]:
            self.refused(code, "inspect", {"command": ["inputs", "run.cap", *words]})
        self.assertEqual(sorted(os.listdir(self.dir)), files)

    def test_inputs_refuses_damage_and_says_when_the_file_is_cut(self):
        self.recorded(frames=70)
        path = pathlib.Path(self.dir, "run.cap")
        whole = path.read_bytes()
        second = whole.index(b"SEG1", whole.index(b"SEG1") + 4)
        block = second + 12 + struct.unpack_from("<I", whole, second + 4)[0]
        path.write_bytes(whole[:block] + bytes([whole[block] ^ 1]) + whole[block + 1:])
        damaged = {"command": ["inputs", "run.cap", "--changes"]}
        self.refused("damaged_capture", "inspect", damaged)
        self.assertNotIn("result", json.loads(self.raw("inspect", damaged).stdout))
        path.write_bytes(whole[:block])
        answer = self.inspect("inputs", "run.cap", "--changes")
        self.assertEqual((answer["complete"], len(answer["rows"])), (False, 1))
        self.refused("capture", "inspect", {"command": ["inputs", "run.cap", "--to", "65"]})
        path.write_bytes(whole[:20])
        self.refused("capture", "inspect", {"command": ["inputs", "run.cap"]})

    def test_held_inputs_do_not_expand_in_the_header(self):
        plan = [{"at": 4, "for": 99996, "keys": ["A"]}]
        r = self.recorded(frames=100000, until=[KEYS, "==", 1022], inputs=plan)
        self.assertEqual(r["frames"], 5)
        info = self.inspect("info", "run.cap")
        self.assertLess(r["bytes"], 8192)
        self.assertEqual(json.loads(info["capture"]["options"])["inputs"], plan)
        self.assertEqual(info["script_frames"], 0)

    def test_recording_rejects_a_truncated_path(self):
        self.refused("bad_request", "run", dict(self.CONSOLE, frames=1, record={"file": "a.cap\0b"}))
        self.assertFalse(pathlib.Path(self.dir, "a.cap").exists())

    def test_outputs_in_one_directory_must_have_distinct_names(self):
        pathlib.Path(self.dir, "sub").mkdir()
        os.symlink(".", pathlib.Path(self.dir, "alias"))
        self.open("a", pictures=True)
        for kwargs in ({"record": self.RECORD}, {"keep": "sub/../run.cap"}):
            self.refused("bad_request", "run", dict(session="a", frames=1,
                         media={"png": "alias/run.cap"}, **kwargs))
        self.assertEqual(self.frame("a"), 0)
        self.assertFalse(pathlib.Path(self.dir, "run.cap").exists())
        self.call("close", {"session": "a"})
        result = self.raw("batch", dict(self.CONSOLE, processes=1, frames=1, variants=[
            {"record": self.RECORD}, {"keep": "./run.cap"}, {"media": {"png": "alias/run.cap"}},
            {"keep": "sub/run.cap"}]))
        rows = [v["result"] for v in json.loads(result.stdout)["variants"]]
        self.assertEqual([v.get("error", {}).get("code") for v in rows],
                         [None, "bad_request", "bad_request", None])
        self.assertEqual(self.inspect("verify", "run.cap")["frames"], 1)

    def test_an_export_error_does_not_change_a_finished_recording(self):
        self.refused("io", "run", dict(self.CONSOLE, frames=2, record=self.RECORD,
                                        media={"png": "missing/output.png"}))
        info = self.inspect("info", "run.cap")
        self.assertEqual((info["frames"], info["error"]), (2, ""))

    def test_keep_does_not_replace_a_capture_completed_during_the_run(self):
        self.open("a")
        client = self.start("run", {"session": "a", "frames": LONG, "keep": "run.cap"})
        self.wait_until_busy("a")
        self.recorded(frames=1)
        self.call("stop", {"session": "a"})
        status, answer = self.finish(client)
        self.assertEqual(status, 1)
        self.assertIn(answer["error"]["code"], ("bad_request", "file_exists"))
        self.assertEqual(self.inspect("verify", "run.cap")["frames"], 1)
        self.call("close", {"session": "a"})

    def test_a_client_stop_is_in_the_recording(self):
        self.open("a")
        client = self.start("run", {"session": "a", "frames": LONG, "record": self.RECORD})
        self.wait_until_busy("a")
        self.call("stop", {"session": "a"})
        status, answer = self.finish(client)
        self.assertEqual((status, answer["stopped"]), (0, "stop"))
        info = self.inspect("info", "run.cap")
        self.assertEqual(info["frames"], answer["frames"])
        self.assertIn("stopped", info["error"])
        self.call("close", {"session": "a"})

    def test_a_run_that_stops_early_says_why_in_the_file(self):
        self.assertEqual(self.recorded(frames=9, until=[KEYS, "==", 1022], inputs=[
            {"at": 4, "keys": ["A"]}])["frames"], 5)
        self.assertEqual(self.inspect("info", "run.cap")["error"], "")
        os.remove(os.path.join(self.dir, "run.cap"))
        # on frame 3 the held poke has lost its pointer
        failed = self.raw("run", dict(self.CONSOLE, frames=9, record=self.RECORD, pokes=[
            {"at": 0, "addr": "0x02000100@u32", "value": 0x02200000},
            {"at": 3, "addr": "0x02000100@u32", "value": 0},
            {"at": 0, "addr": "[0x02000100]@u8", "value": 1, "hold": True}]))
        answer = json.loads(failed.stdout)
        self.assertEqual((failed.returncode, answer["error"]["code"]), (1, "poke_failed"))
        self.assertEqual((answer["recorded"]["frames"], answer["recorded"]["complete"]),
                         (3, True))
        info = self.inspect("info", "run.cap")
        self.assertEqual((info["frames"], info["complete"]), (3, True))
        self.assertIn("pokes[2] on frame 3", info["error"])

    def test_a_file_that_is_there_stays(self):
        path = pathlib.Path(self.dir, "run.cap")
        path.write_bytes(b"mine")
        error = self.refused("file_exists", "run", dict(self.CONSOLE, frames=1,
                                                        record=self.RECORD))
        self.assertIn("run.cap already exists", error["message"])
        self.assertEqual(path.read_bytes(), b"mine")
        self.refused("file_exists", "run", dict(self.CONSOLE, frames=1,
                                                record={"file": "state.mln"}))

    def test_a_run_that_does_not_start_leaves_no_file(self):
        self.refused("expect_failed", "run", dict(self.CONSOLE, record=self.RECORD,
                                                  expect=[[COUNT, "==", 0]]))
        self.refused("no_file", "run", dict(self.CONSOLE, record=self.RECORD, state="none.mln"))
        self.refused("io", "run", dict(self.CONSOLE, record={"file": "no/run.cap"}))
        self.assertEqual(sorted(os.listdir(self.dir)), ["bios", "game.nds", "state.mln"])

    def test_requests_that_cannot_be_recorded(self):
        for says, more in (
                ("keep: a recorded run", {"keep": "a.json"}),
                ("max_hits: a recorded run", {"max_hits": 5}),
                ("frames: a run without frames", {"frames": 0}),
                ("record.file: missing", {"record": {}}),
                ("record: expected an object", {"record": "run.cap"}),
                ("record.file: an empty path", {"record": {"file": ""}}),
                ("record.video: unknown field", {"record": {"file": "run.cap", "video": True}}),
                ("record.sound: expected true or", {"record": {"file": "run.cap", "sound": 1}}),
                ("trace.long: it is 4097 bytes", {"trace": {"long": "0x02000000@hex:4097"}}),
                ("breaks[1].capture.x: an earlier", {"breaks": [
                    dict(Breaks.STORE9, capture={"x": "r0"}),
                    dict(Breaks.STORE7, capture={"x": "r2@hex:2"})]})):
            error = self.refused("bad_request", "run", dict(self.CONSOLE, **dict({
                "record": self.RECORD, "frames": 2}, **more)))
            self.assertEqual(error["message"][:len(says)], says)

    def test_carry_follows_the_point_across_branches_batches_and_recordings(self):
        a = {"session": "a"}
        loaded = dict(a, point="loaded")
        self.open("a")
        self.call("point", dict(a, name="loaded"))
        fresh = self.call("run", dict(a, frames=2))["id"]
        self.assertNotIn("sprite_lines", fresh)
        answer = self.call("back", dict(loaded, keep_sprite_lines=True))
        stamp = answer["sprite_lines"]
        self.assertRegex(stamp, "^[0-9a-f]{16}$")
        self.assertEqual(answer["frame"], 0)
        changed = dict(fresh, sprite_lines=stamp)
        self.call("point", dict(a, name="carried"))
        result = self.call("run", dict(a, frames=1, record=self.RECORD))
        self.assertEqual(result["id"], changed)
        self.assertEqual(json.loads(self.inspect("info", "run.cap")["capture"]["options"])["sprite_lines"], stamp)
        choices = self.call("batch", dict(loaded, frames=1, variants=[{}]))
        self.assertEqual(choices["variants"][0]["result"]["id"], fresh)
        self.assertNotIn("sprite_lines", self.call("back", loaded))
        self.assertEqual(self.call("run", dict(a, frames=0))["id"], fresh)
        self.call("branch", dict(a, point="carried", **{"as": "b"}))
        self.assertEqual(self.call("run", {"session": "b", "frames": 1})["id"], changed)
        self.call("back", dict(a, point="carried"))
        traces = {"first": "0x02000500@hex:4", "second": "0x02000600@hex:4"}
        self.call("run", dict(a, frames=3, trace=traces, keep="id.json"))
        self.assertEqual(json.loads(pathlib.Path(self.dir, "id.json").read_bytes())["id"], changed)
        self.assertEqual(self.call("batch", dict(a, frames=1, variants=[{}]))["variants"][0]["result"]["id"], changed)
        self.assertEqual(self.call("query", {"run": "id.json"})["id"], changed)
        self.assertEqual(self.call("compare_arrays", dict(Arrays.COMPARE, run="id.json"))["id"], changed)
        self.call("back", loaded)
        self.call("run", dict(a, frames=3, trace=traces, keep="fresh.json"))
        both = self.call("compare", {"a": "fresh.json", "b": "id.json"})
        self.assertEqual(both["a"]["id"], fresh)
        self.assertEqual(both["b"]["id"], changed)
        self.refused("bad_request", "back", dict(a, point="carried", keep_sprite_lines=True))

    def test_sprite_carry_only_changes_the_prepared_scanline(self):
        # Eight red pixels at the top left. The rest of tile one and all
        # of tile zero (used by the other objects) stay transparent.
        arm9 = []
        for address, value, store in [
                (0x04000304, 0x8203, 0xE1C010B0),  # power, A on top
                (0x04000240, 0x82, 0xE5C01000),    # VRAM A to objects
                (0x04000000, 0x11000, 0xE5801000),
                (0x05000202, 31, 0xE1C010B0),
                (0x06400020, 0x11111111, 0xE5801000),
                (0x07000004, 1, 0xE1C010B0)]:
            arm9 += [0xE59F0008, 0xE59F1008, store, 0xEA000001, address, value]
        arm9.append(0xEAFFFFFE)
        pathlib.Path(self.dir, "sprite.nds").write_bytes(build_rom(arm9))
        rom = {"rom": "sprite.nds", "bios": "bios"}
        self.call("open", dict(rom, session="prep"))
        self.call("run", {"session": "prep", "frames": 3})
        self.call("save", {"session": "prep", "file": "sprite.mln"})
        self.call("close", {"session": "prep"})
        stamps = []
        for session, draw in (("draw", True), ("defer", False)):
            a = {"session": session}
            self.call("open", dict(rom, **a, state="sprite.mln", pictures=draw))
            self.call("point", dict(a, name="start"))
            back = dict(a, point="start", keep_sprite_lines=True)
            empty = self.call("back", back)["sprite_lines"]
            self.call("run", dict(a, frames=2))
            stamp = self.call("back", back)["sprite_lines"]
            self.assertNotEqual(stamp, empty)
            stamps.append(stamp)
        self.assertEqual(stamps[0], stamps[1])
        direct = self.call("run", dict(rom, state="sprite.mln", sprite_prelude={"frames": 2},
                                       frames=1, media={"png": "direct.png"}))
        self.assertEqual(stamps[0], direct["id"]["sprite_lines"])
        self.assertEqual(self.screens("direct.png")[0], bytes([251, 0, 0]) * 8 + bytes(256 * 192 * 3 - 24))
        for kind, carry in (("kept", True), ("plain", False)):
            if not carry:
                self.call("back", {"session": "draw", "point": "start"})
            name = kind + ".png"
            self.call("run", {"session": "draw", "frames": 1, "media": {"png": name}})
            top, _ = self.screens(name)
            red = bytes([251, 0, 0]) * 8 if carry else bytes(24)
            self.assertEqual(top[:24], red)
            self.assertEqual(top[24:], bytes(len(top) - 24))

    def test_a_failed_first_sound_write_cannot_create_a_false_load_point(self):
        def no_room():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (512, 512))

        a = {"session": "a"}
        self.call("open", dict(self.CONSOLE, **a), preexec=no_room)
        self.call("point", dict(a, name="safe"))
        record = {"file": "failed.cap", "sound": True}
        # Make the header itself bigger than the limit, so writing the
        # held sound sample fails before instruction execution starts.
        trace = {f"counter_at_load_{i}": COUNT for i in range(40)}
        self.refused("record_failed", "run", dict(a, frames=1, record=record, trace=trace,
                                                 pokes=[{"at": 0, "addr": COUNT, "value": 1234}]))
        self.assertEqual(self.frame("a"), 0)
        self.refused("session_broken", "point", dict(a, name="unsafe"))
        self.call("back", dict(a, point="safe"))
        self.call("point", dict(a, name="good"))
        self.assertEqual(self.call("run", dict(a, frames=1))["at"], 1)

    def test_a_sprite_prelude_is_part_of_the_recording(self):
        p = {"frames": 3, "inputs": [{"at": 1, "keys": ["A"]}]}
        run = dict(self.CONSOLE, frames=2, record=self.RECORD, sprite_prelude=p)
        result = self.call("run", run)
        stamp = result["id"]["sprite_lines"]
        self.assertRegex(stamp, "^[0-9a-f]{16}$")
        options = json.loads(self.inspect("info", "run.cap")["capture"]["options"])
        self.assertEqual(options["sprite_prelude"], p)
        self.assertEqual(options["sprite_lines"], stamp)
        self.open("a")
        self.call("point", {"session": "a", "name": "base"})
        self.call("run", dict(p, session="a"))
        back = self.call("back", {"session": "a", "point": "base", "keep_sprite_lines": True})
        self.assertEqual(stamp, back["sprite_lines"])
        self.assertEqual(self.call("run", {"session": "a", "frames": 2})["id"], result["id"])
        self.refused("bad_request", "run", {"session": "a", "frames": 2, "sprite_prelude": p})
        self.assertEqual(self.frame("a"), 2)

    def test_sprite_prelude_rejects_unreplayable_requests_before_recording(self):
        for prior in (False, {}, {"frames": 0}, {"frames": 100001},
                      {"frames": 1, "inputs": [{"at": 1, "keys": ["B"]}]},
                      {"frames": 1, "record": self.RECORD}, {"frames": 1, "pokes": []}):
            with self.subTest(prior=prior):
                self.refused("bad_request", "run", dict(self.CONSOLE, frames=1,
                                                       sprite_prelude=prior, record=self.RECORD))
        for extra in ({"state": ""}, {"stream": "not_read"}):
            self.refused("bad_request", "run", dict(self.CONSOLE, frames=1,
                                                   sprite_prelude={"frames": 2}, record=self.RECORD, **extra))
        self.assertFalse(pathlib.Path(self.dir, "run.cap").exists())

    def test_carry_requires_a_loaded_point_and_a_boolean(self):
        self.open("a")
        self.call("run", {"session": "a", "frames": 2})
        self.call("open", {"session": "b", "rom": "game.nds", "bios": "bios"})
        for name in ("a", "b"):
            self.call("point", {"session": name, "name": "p"})
            self.call("run", {"session": name, "frames": 1})
            for flag in (True, "true"):
                self.refused("bad_request", "back", {"session": name, "point": "p", "keep_sprite_lines": flag})
            self.assertEqual(self.frame(name), 3 if name == "a" else 1)
            self.call("back", {"session": name, "point": "p", "keep_sprite_lines": False})

    def test_capture_from_a_running_session(self):
        self.open("a")
        self.refused("picture_unavailable", "run", {"session": "a", "frames": 1,
                     "record": dict(self.RECORD, pictures=True)})
        self.assertEqual(self.frame("a"), 0)
        self.assertFalse(pathlib.Path(self.dir, "run.cap").exists())
        live = self.call("run", {"session": "a", "frames": 7, "record": self.RECORD})
        self.assertEqual(live["recorded"]["frames"], 7)
        self.assertTrue(live["recorded"]["complete"])
        self.assertEqual(self.frame("a"), 7)
        self.refused("file_exists", "run", {"session": "a", "frames": 1, "record": self.RECORD})
        self.assertEqual(self.frame("a"), 7)
        self.assertEqual(self.inspect("verify", "run.cap")["frames"], 7)
        self.call("close", {"session": "a"})
        self.open("p", pictures=True)
        self.call("run", {"session": "p", "frames": 4})
        self.call("point", {"session": "p", "name": "start"})
        for file in ["a.cap", "b.cap"]:
            r = self.call("run", {"session": "p", "frames": 19, "from": 2, "hashes": True,
                                  "record": {"file": file, "pictures": True, "sound": True}})
            self.assertEqual((r["session_frame"], r["at"], r["recorded"]["frames"]), (4, 23, 17))
            self.assertNotIn("kept_in", r)
            self.call("back", {"session": "p", "point": "start"})
        self.assertTrue(self.inspect("diff", "a.cap", "b.cap")["same"])
        self.call("close", {"session": "p"})

    def test_a_frame_too_large_to_record_preserves_the_session_and_point(self):
        self.open("a")
        self.call("point", {"session": "a", "name": "before"})
        hit = dict(Breaks.STORE9, capture={"block": "0x02000000@hex:8192"})
        self.refused("record_failed", "run", {
            "session": "a", "frames": 2, "record": self.RECORD, "breaks": [hit]})
        info = self.inspect("info", "run.cap")
        self.assertEqual((info["frames"], info["complete"]), (0, True))
        self.assertIn("frame 0 is not recorded", info["error"])
        self.assertEqual(self.frame("a"), 1)
        self.call("back", {"session": "a", "point": "before"})
        self.assertEqual(self.frame("a"), 0)
        self.call("close", {"session": "a"})

    def test_a_batch_can_record_each_variant(self):
        rec = dict(self.RECORD, pictures=True, sound=True)
        params = dict(self.CONSOLE, frames=4, variants=[
            {"record": rec}, {"record": dict(rec, file="b.cap")}, {"name": "plain"}])
        variants = self.call("batch", params)["variants"]
        for i in (0, 1):
            self.assertEqual(variants[i]["result"]["recorded"]["frames"], 4)
        self.assertNotIn("recorded", variants[2]["result"])
        self.assertTrue(self.inspect("diff", "run.cap", "b.cap")["same"])
        other = {"file": "c.cap"}
        self.refused("bad_request", "batch", dict(params, record=other))
        self.assertFalse(pathlib.Path(self.dir, "c.cap").exists())
        collision = self.raw("batch", dict(self.CONSOLE, frames=3, variants=[
            {"record": other}, {"media": {"png": "c.cap"}}]))
        result = json.loads(collision.stdout)["variants"]
        self.assertTrue(result[0]["result"]["ok"])
        self.assertEqual(result[1]["result"]["error"]["code"], "bad_request")
        self.assertEqual(self.inspect("verify", "c.cap")["frames"], 3)

    def test_record_and_summary(self):
        options = {"pictures": True, "sound": True}
        q = dict(self.CONSOLE, frames=7, media=options)
        direct = self.call("run", q)
        recorded = self.call("run", dict(q, record=dict(self.RECORD, **options)))
        self.assertEqual(recorded["media"], direct["media"])
        self.assertEqual(self.inspect("verify", "run.cap")["frames"], 7)
        self.refused("bad_request", "run", dict(q, record={"file": "new.cap"}, media={"png": "new.cap"}))
        self.assertFalse(pathlib.Path(self.dir, "new.cap").exists())

    def test_a_disk_that_fills_up(self):
        """The segment that no longer fits is lost, the one before it is there."""
        one = self.recorded(frames=64, hashes=True)["bytes"]
        os.remove(os.path.join(self.dir, "run.cap"))
        # Room for the header and only a little of the next segment.
        room = one + 100

        def no_room():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (room, room))

        failed = self.raw("run", dict(self.CONSOLE, frames=200, hashes=True, record=self.RECORD),
                          preexec=no_room)
        answer = json.loads(failed.stdout)
        self.assertEqual((failed.returncode, answer["error"]["code"]), (1, "record_failed"))
        self.assertEqual((answer["recorded"]["frames"], answer["recorded"]["complete"]),
                         (64, False))
        info = self.inspect("info", "run.cap")
        self.assertEqual((info["frames"], info["complete"]), (64, False))
        self.assertEqual(len(self.rows("state")), 64)
        self.assertTrue(answer["more_hashes"].startswith("64 more"))

    def test_an_unwritten_segment_is_never_offered_for_inspection(self):
        def no_room():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (2048, 2048))

        request = dict(self.CONSOLE, frames=64, hashes=True, record=self.RECORD,
                       trace={"n": COUNT}, walks=self.ASKED["walks"],
                       breaks=self.ASKED["breaks"][:1], watches=self.ASKED["watches"])
        failed = self.raw("run", request, preexec=no_room)
        answer = json.loads(failed.stdout)
        self.assertEqual((failed.returncode, answer["error"]["code"]), (1, "record_failed"))
        self.assertEqual((answer["recorded"]["frames"], answer["recorded"]["complete"]),
                         (0, False))
        self.assertEqual(self.inspect("info", "run.cap")["frames"], 0)
        self.assertNotIn("more_hashes", answer)
        self.assertNotIn("more", answer["trace"]["n"])
        self.assertNotIn("more", answer["walks"]["words"])
        for log, count in [(answer["breaks"]["nine"], "hits"),
                           (answer["watches"]["flash"], "writes")]:
            self.assertGreater(log[count], 0)
            self.assertEqual(log["stored"], 0)
            self.assertIn("record", log["dropped"])
            self.assertNotIn("more", log)

    def test_a_cut_variant_names_its_capture(self):
        variants = [dict(record=self.RECORD, trace={"n": COUNT})] + [{"bad": 0}] * 159
        result = self.raw("batch", dict(self.CONSOLE, frames=1, variants=variants))
        first = json.loads(result.stdout)["variants"][0]["result"]
        self.assertTrue(first["cut"])
        self.assertEqual(first["recorded"]["file"], "run.cap")
        self.assertEqual(first["recorded"]["frames"], 1)
        self.assertIn("inspect", first["next"])
        self.assertNotIn("keep", first["next"])


class Mcp(Case):
    META = {"io.modelcontextprotocol/protocolVersion": "2026-07-28",
            "io.modelcontextprotocol/clientCapabilities": {}}
    CLIENT = {"protocolVersion": "2025-06-18", "capabilities": {},
              "clientInfo": {"name": "t", "version": "1"}}

    def setUp(self):
        super().setUp()
        self.server = subprocess.Popen(
            [PROGRAM, "mcp"], cwd=self.dir, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            env=dict(os.environ, BLOODMELON_DIR=self.sessions), bufsize=0)
        self.buffer = b""
        self.id = 0

    def tearDown(self):
        # Several tests close a pipe themselves. Python 3.12 communicate()
        # tries to flush stdin even when the client has already closed it.
        with self.server:
            if self.server.poll() is None:
                self.server.kill()
        super().tearDown()

    def send(self, message):
        line = message if isinstance(message, bytes) else json.dumps(message).encode()
        self.server.stdin.write(line + b"\n")

    def test_a_closed_output_pipe_ends_the_server_cleanly(self):
        # Close during a write, after poll has found a reader. One reply is
        # bigger than this pipe. Waiting on the reader is deterministic.
        fcntl.fcntl(self.server.stdout, fcntl.F_SETPIPE_SZ, 4096)
        for i in range(8):
            self.send({"jsonrpc": "2.0", "id": i, "method": "tools/list",
                       "params": {"_meta": self.META}})
        self.assertTrue(select.select([self.server.stdout], [], [], 10)[0])
        self.assertTrue(self.server.stdout.read(1))
        self.server.stdout.close()
        self.server.stdin.close()
        self.assertEqual(self.server.wait(timeout=10), 0)

    def receive(self):
        until = time.monotonic() + 30
        while b"\n" not in self.buffer:
            ready = select.select([self.server.stdout], [], [], max(0, until - time.monotonic()))
            self.assertTrue(ready[0], "no answer")
            chunk = os.read(self.server.stdout.fileno(), 65536)
            self.assertTrue(chunk, "the server ended")
            self.buffer += chunk
        line, self.buffer = self.buffer.split(b"\n", 1)
        return json.loads(line)

    def request(self, method, params=None, meta=True):
        self.id += 1
        params = dict(params or {})
        if meta:
            params["_meta"] = self.META
        self.send({"jsonrpc": "2.0", "id": self.id, "method": method, "params": params})
        answer = self.receive()
        self.assertEqual(answer["id"], self.id)
        return answer

    def refusal(self, method, params=None, meta=True):
        return self.request(method, params, meta)["error"]["code"]

    def tool(self, name, arguments):
        result = self.request("tools/call", {"name": name, "arguments": arguments})["result"]
        return result["content"][0]["text"], result["isError"]

    def calling(self, id, name, arguments):
        return {"jsonrpc": "2.0", "id": id, "method": "tools/call",
                "params": {"_meta": self.META, "name": name, "arguments": arguments}}

    def send_long_run(self, id):
        self.send(self.calling(id, "run", dict(self.CONSOLE, frames=LONG)))

    def cancel(self, id):
        self.send({"jsonrpc": "2.0", "method": "notifications/cancelled",
                   "params": {"requestId": id}})

    def test_discovery_and_the_list_of_tools(self):
        found = self.request("server/discover")["result"]
        self.assertEqual(found["supportedVersions"], ["2026-07-28"])
        self.assertIn("tools", found["capabilities"])
        tools = self.request("tools/list")["result"]["tools"]
        shown = self.call("help")["operations"]
        self.assertEqual([t["name"] for t in tools] + ["mcp"],
                         [n for n in shown if n != "mcp"] + ["mcp"])
        for t in tools:
            self.assertEqual(t["inputSchema"]["additionalProperties"], False)
            self.assertEqual(list(t["inputSchema"]["properties"]),
                             [a.lstrip("*") for a in shown[t["name"]]["arguments"]])
            self.assertEqual(t["inputSchema"]["required"],
                             [a[1:] for a in shown[t["name"]]["arguments"] if a[0] == "*"])

    def test_pixel_changes_in_a_crop(self):
        pathlib.Path(self.dir, "steps.nds").write_bytes(build_rom(COLOUR9, LEVEL7))
        self.call("run", {"rom": "steps.nds", "bios": "bios", "frames": 6,
                          "record": {"file": "run.cap", "pictures": True}})
        words = ["pixel-changes", "run.cap", "--crop", "10,2,80,7", "--from", "1", "--to", "5"]
        for flags, count in [([], 3), (["--limit", "2"], 2), (["--count"], 3)]:
            args = {"command": words + flags}
            response, failed = self.tool("inspect", args)
            self.assertFalse(failed, response)
            self.assertEqual(json.loads(response), self.call("inspect", args))
            page = json.loads(response)["result"]
            self.assertEqual((page["compared"], page["count"]), (count, count))
            self.assertEqual(page["cut"], count < 3)
            self.assertEqual(page.get("next"), "--from 3" if count == 2 else None)
            expected = [] if "--count" in flags else [(i + 2, 560) for i in range(count)]
            self.assertEqual([(r["seq"], r["pixels"]) for r in page["rows"]], expected)

    def test_inspect_uses_the_same_queries_and_errors_on_both_connections(self):
        help_text, failed = self.tool("inspect", {"command": ["help"]})
        self.assertFalse(failed)
        self.assertEqual(json.loads(help_text), self.call("inspect", {"command": ["help"]}))
        self.assertIn("verify", json.loads(help_text)["commands"])
        self.assertIn("pixel-changes", json.loads(help_text)["commands"])
        self.assertIn("inputs", json.loads(help_text)["commands"])
        pathlib.Path(self.dir, "cut.cap").write_bytes(b"bad")
        for words, code in [(["verify", "cut.cap"], "damaged_capture"),
                            (["pixel-changes", "run.cap", "--count", "--limit", "2"], "bad_request"),
                            (["wav", "cut.cap", ""], "bad_request"),
                            (["info", "cut.cap\0.c"], "bad_request"),
                            (["info", "cut.cap", "--unknown"], "bad_request")]:
            args = {"command": words}
            response, failed = self.tool("inspect", args)
            self.assertTrue(failed, words)
            cli = self.raw("inspect", args)
            self.assertEqual(cli.returncode, 1)
            answer = json.loads(response)
            self.assertEqual(answer, json.loads(cli.stdout))
            self.assertEqual(answer["error"]["code"], code)
            self.assertTrue(answer["error"]["next"])
            if code == "damaged_capture":
                self.assertEqual(answer["result"]["frames"], 0)
                self.assertTrue(answer["result"]["fault"])

    def test_the_earlier_revisions_begin_with_initialize(self):
        started = self.request("initialize", self.CLIENT, meta=False)["result"]
        self.assertEqual(started["protocolVersion"], "2025-06-18")
        self.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        listed = self.request("tools/list", meta=False)["result"]
        self.assertEqual(list(listed), ["tools"])
        self.assertGreater(len(listed["tools"]), 10)
        called = self.request("tools/call", {"name": "help"}, meta=False)["result"]
        self.assertEqual(list(called), ["content", "isError"])
        self.assertEqual(self.request("ping", meta=False)["result"], {})
        self.assertEqual(self.refusal("server/discover", meta=False), -32601)
        self.assertEqual(self.refusal("initialize", self.CLIENT, meta=False), -32600)
        for asked in ("2099-01-01", "2025-03-26"):
            self.tearDown()
            self.setUp()
            newer = self.request("initialize", dict(self.CLIENT, protocolVersion=asked), meta=False)
            self.assertEqual(newer["result"]["protocolVersion"], "2025-11-25")

    def test_initialize_has_its_parameters_and_its_place(self):
        self.assertEqual(self.refusal("initialize", meta=False), -32602)
        for info in ({}, {"name": 1, "version": "1"}, {"name": "t", "version": False}):
            self.assertEqual(self.refusal("initialize", dict(self.CLIENT, clientInfo=info),
                                          meta=False), -32602)
        for missing in ("protocolVersion", "capabilities", "clientInfo"):
            params = {k: v for k, v in self.CLIENT.items() if k != missing}
            self.assertEqual(self.refusal("initialize", params, meta=False), -32602, missing)
        self.assertEqual(self.refusal("tools/list", meta=False), -32602)
        self.request("tools/list")
        self.assertEqual(self.refusal("initialize", self.CLIENT, meta=False), -32600)

    def test_a_modern_connection_has_no_legacy_ping(self):
        self.request("server/discover")
        self.assertEqual(self.refusal("ping", meta=False), -32601)

    def test_a_connection_cannot_switch_versions_after_initialize(self):
        self.request("initialize", self.CLIENT, meta=False)
        self.assertEqual(self.refusal("tools/list"), -32600)
        self.assertEqual(list(self.request("tools/list", meta=False)["result"]), ["tools"])

    def test_an_unsolicited_answer_gets_no_answer(self):
        self.send({"jsonrpc": "2.0", "id": None, "error": {"code": -1, "message": "bad"}})
        self.assertIn("result", self.request("server/discover"))

    def test_two_numeric_zero_ids_refer_to_one_call(self):
        self.send_long_run(0)
        self.assertTrue(wait_for(self.children))
        call = json.dumps(self.calling(0, "help", {})).replace('"id": 0', '"id": -0')
        self.send(call.encode())
        answer = self.receive()
        self.assertEqual((answer["id"], answer["error"]["code"]), (0, -32600))
        self.send(b'{"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":-0}}')
        self.request("server/discover")
        self.assertEqual(self.children(), [])

    def test_an_oversized_line_does_not_lose_the_next_message(self):
        messages = b" " * (16 << 20) + b'\n{"jsonrpc":"2.0","id":2,"method":"ping"}\n'
        answers, _ = self.server.communicate(messages, timeout=15)
        refused, ping = map(json.loads, answers.splitlines())
        self.assertEqual(refused["error"]["code"], -32600)
        self.assertEqual((ping["id"], ping["result"]), (2, {}))

    def test_ids_are_strings_or_integers_used_once(self):
        for bad in (None, True, {"a": 1}, [1], 1.5):
            self.send({"jsonrpc": "2.0", "id": bad, "method": "ping"})
            answer = self.receive()
            self.assertEqual((answer["id"], answer["error"]["code"]), (None, -32600), bad)
        call = json.dumps(self.calling("one", "run", dict(self.CONSOLE, frames=LONG))).encode()
        # the second comes while the first waits to start, the third while it runs
        for lines in (call + b"\n" + call, call):
            self.send(lines)
            answer = self.receive()
            self.assertEqual((answer["id"], answer["error"]["code"]), ("one", -32600))
            self.assertTrue(wait_for(self.children))

    def test_cancel_ends_the_call_it_names(self):
        self.send_long_run("x")
        self.send_long_run("y")
        self.assertTrue(wait_for(lambda: len(self.children()) == 2))
        first, second = self.children()
        for cancelled, left in (("y", [first]), ("z", [first]), ("x", [])):
            self.cancel(cancelled)
            self.request("server/discover")
            self.assertEqual(self.children(), left, cancelled)

    def test_a_call_has_no_hand_on_the_transport_and_dies_with_its_server(self):
        self.send_long_run(1)
        child = wait_for(self.children)[0]

        def ends():
            return [descriptors(child).get(fd) for fd in (0, 1)]

        wait_for(lambda: ends() == ["/dev/null"] * 2, timeout=2)
        self.assertEqual(ends(), ["/dev/null"] * 2)
        self.server.kill()
        dead = wait_for(lambda: not alive(child))
        if not dead:
            os.kill(child, signal.SIGKILL)
        self.assertTrue(dead)

    def test_array_comparison_agrees_with_command_line(self):
        args = dict(self.CONSOLE, frames=3, keep="arrays", trace={"a": "0x02000000@hex:4", "b": "0x02000004@hex:4"})
        self.call("run", args)
        request = {"run": "arrays", "field_a": "a", "field_b": "b", "lags": [0, 1], "stride": 4}
        reply, failed = self.tool("compare_arrays", request)
        self.assertFalse(failed, reply)
        self.assertEqual(json.loads(reply), self.call("compare_arrays", request))
        request["lags"] = [0, 0]
        reply, failed = self.tool("compare_arrays", request)
        self.assertTrue(failed)
        self.assertEqual(json.loads(reply), json.loads(self.raw("compare_arrays", request).stdout))

    def test_every_argument_takes_the_type_its_schema_names(self):
        self.tool("run", dict(self.CONSOLE, frames=1, keep="k.json"))
        self.tool("open", dict(self.CONSOLE, session="a"))
        # the arguments are checked before the ROM is read
        no_rom = dict(self.CONSOLE, rom="none")
        base = {"run": no_rom, "open": dict(no_rom, session="o"),
                "batch": {"session": "a", "variants": [{}]},
                "query": {"run": "k.json"}, "compare": {"a": "k.json", "b": "k.json"},
                "point": {"session": "a", "name": "p"},
                "back": {"session": "a", "point": "p"}, "drop": {"session": "a", "point": "p"},
                "branch": {"session": "a", "as": "c"}, "save": {"session": "a", "file": "f.mln"},
                "points": {"session": "a"}, "stop": {"session": "a"}, "close": {"session": "none"}}
        sample = {"string": "x", "integer": 1, "boolean": False, "array": [], "object": {}}
        # a number may also come as a string
        mistake = r"\b\S*: (expected |x is not an integer )"
        wrong = []
        for tool in self.request("tools/list")["result"]["tools"]:
            for name, schema in tool["inputSchema"]["properties"].items():
                args = dict(base.get(tool["name"], {}), **{name: sample[schema["type"]]})
                text, _ = self.tool(tool["name"], args)
                message = json.loads(text).get("error", {}).get("message", "")
                if re.match(name + mistake, message):
                    wrong.append((tool["name"], message))
        self.assertEqual(wrong, [])

    def test_refusals(self):
        self.assertEqual(self.request("tools/list", meta=False)["error"]["code"], -32602)
        self.send({"jsonrpc": "2.0", "id": 50, "method": "tools/list", "params": {"_meta": {
            "io.modelcontextprotocol/protocolVersion": "2099-01-01"}}})
        error = self.receive()["error"]
        self.assertEqual((error["code"], error["data"]["requested"]), (-32022, "2099-01-01"))
        self.assertEqual(self.request("tools/call", {"name": "rn"})["error"]["code"], -32602)
        self.assertEqual(self.request("prompts/list")["error"]["code"], -32601)
        self.send(b"{")
        self.assertEqual(self.receive()["error"]["code"], -32700)
        self.send({"id": 51, "method": "ping"})
        self.assertEqual(self.receive()["error"]["code"], -32600)
        self.send(b'{"jsonrpc":"2.0","id":52,"method":"ping","params":{"x":"\xff"}}')
        self.assertEqual(self.receive()["error"]["code"], -32700)
        self.assertEqual(self.refusal(""), -32601)
        self.assertEqual(self.refusal("ping"), -32601)
        self.assertEqual(self.refusal("tools/list", {"cursor": "x"}), -32602)
        self.assertEqual(self.refusal("tools/call", {"name": "help", "arguments": "x"}), -32602)
        for params in (5, [], {"_meta": dict(self.META, **{
                "io.modelcontextprotocol/clientCapabilities": None})}):
            self.send({"jsonrpc": "2.0", "id": 53, "method": "tools/list", "params": params})
            self.assertEqual(self.receive()["error"]["code"], -32602, params)
        self.send({"jsonrpc": "2.0", "id": 54, "method": "ping", "params": {"_meta": {
            "io.modelcontextprotocol/protocolVersion": "2099-01-01"}}})
        self.assertEqual(self.receive()["error"]["code"], -32022)

    def test_answers_are_the_command_lines_byte_for_byte(self):
        run = dict(self.CONSOLE, frames=3, trace={"n": COUNT}, hashes=True)
        calls = [("run", run), ("run", dict(run, frams=1)), ("run", dict(run, bios="none")),
                 ("batch", dict(run, variants=[{}, {"frames": 1}])), ("help", {}),
                 ("sessions", {}), ("points", {"session": "none"})]
        for name, args in calls:
            text, failed = self.tool(name, args)
            line = self.raw(name, args)
            self.assertEqual(text + "\n", line.stdout.decode(), name)
            self.assertEqual(failed, line.returncode != 0, name)

    def test_a_session_outlives_the_server(self):
        text, failed = self.tool("open", dict(self.CONSOLE, session="a"))
        self.assertFalse(failed, text)
        self.tool("run", {"session": "a", "frames": 3})
        self.server.stdin.close()
        self.assertEqual(self.server.wait(timeout=10), 0)
        self.assertEqual(self.frame("a"), 3)

    def test_a_cancelled_call_gets_no_answer(self):
        self.send_long_run("long")
        started = time.monotonic()
        self.assertIn("supportedVersions", self.request("server/discover")["result"])
        self.cancel("long")
        self.assertIn("supportedVersions", self.request("server/discover")["result"])
        self.assertLess(time.monotonic() - started, 5)
        self.assertEqual(self.children(), [])
        self.server.stdin.close()
        self.assertEqual(self.server.wait(timeout=10), 0)
        self.assertEqual(self.server.stdout.read(), b"")

    def test_calls_are_answered_after_the_end_of_input(self):
        """More of them than run side by side, and the last without its newline."""
        text = "\n".join(json.dumps(self.calling(i, "sessions", {})) for i in range(16))
        done = command(self.sessions, "mcp", cwd=self.dir, text=text.encode())
        self.assertEqual(done.returncode, 0)
        answers = [json.loads(line) for line in done.stdout.splitlines()]
        self.assertEqual(sorted(a["id"] for a in answers), list(range(16)))
        self.assertEqual([a["result"]["isError"] for a in answers], [False] * 16)

    def test_a_call_without_an_end_is_ended_after_the_input(self):
        self.send_long_run(1)
        child = wait_for(self.children)[0]
        self.server.stdin.close()
        answer = self.receive()
        error = json.loads(answer["result"]["content"][0]["text"])["error"]
        self.assertEqual((answer["id"], error["code"]), (1, "stopped"))
        self.assertEqual(self.server.wait(timeout=5), 0)
        self.assertFalse(alive(child))

    def test_the_calls_of_a_client_that_is_gone_end(self):
        self.send_long_run(1)
        child = wait_for(self.children)[0]
        self.server.stdin.close()
        self.server.stdout.close()
        self.assertEqual(self.server.wait(timeout=5), 0)
        self.assertFalse(alive(child))

    def children(self):
        return children(self.server.pid)


if __name__ == "__main__":
    unittest.main()
