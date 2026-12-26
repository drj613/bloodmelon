#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests reuse.py with invented tables and reports. Starts no emulator, judge or assembler."""
import contextlib
import hashlib
import io
import json
import struct
import sys
import tempfile
import unittest
from collections.abc import Callable
from pathlib import Path
from typing import Any

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import reuse  # noqa: E402
from reuse import (FRAMES, GROUPS, MODES, SCENES, WITH, WITHOUT, EvidenceError, Finished,  # noqa: E402
                   Programs, Result, Row)

PROGRAMS = Programs(Path('/invented/judge'), Path('/invented/reference'),
                    Path('/invented/candidate'), Path('/invented/bios'), 'a' * 64, 'b' * 64)
ROMS = {name: Path(f'/invented/{name}.nds') for name in SCENES}
SIDES = ('reference', 'candidate')
START = f'# judge-run v1\n# firmware_sha256 {"c" * 64}\n# start one=1 two=2\n'
MOVED = {'rendering_off', 'both_off'}


def invented(column: str, frame: int, picture: str) -> str:
    if column == 'frame':
        return str(frame)
    if column in reuse.ALWAYS or column.endswith('_n'):
        return str(frame + 1)
    if column.endswith(('_r15', '_cpsr')):
        return f'{frame:08X}'
    seed = picture if column == 'fb_top' else str(frame)
    return hashlib.sha256(f'{column} {seed}'.encode()).hexdigest()[:16]


def make_rows(mode: str, pictures: str) -> list[Row]:
    columns = reuse.ALWAYS + [column for group in MODES[mode] for column in GROUPS[group]]
    return [{column: invented(column, frame, picture) for column in columns}
            for frame, picture in enumerate(pictures)]


def print_rows(rows: list[Row]) -> bytes:
    lines = ['\t'.join(rows[0]), *('\t'.join(row.values()) for row in rows)]
    return (START + '\n'.join(lines) + '\n').encode()


class Invented:
    """Answers every command from tables that a test may change first."""

    def __init__(self) -> None:
        self.commands: dict[str, list[str]] = {}
        self.instead: dict[str, Finished] = {}
        self.edit_report: Callable[[dict[str, Any]], object] = lambda report: None
        self.rows = {(name, mode, side): make_rows(
                         mode, scene.with_state if mode == WITH else scene.without_state)
                     for name, scene in SCENES.items() for mode in MODES for side in SIDES}

    def report(self, name: str, mode: str) -> Finished:
        a, b = (self.rows[name, mode, side] for side in SIDES)
        differing = [frame for frame in range(FRAMES) if a[frame] != b[frame]]
        first = None
        if differing:
            x, y = a[differing[0]], b[differing[0]]
            first = {'frame': differing[0], 'columns': [
                {'name': k, 'a': x[k], 'b': y[k]} for k in x if x[k] != y[k]]}
        report: dict[str, Any] = {
            'tool': 'judge compare', 'protocol': 1, 'state': '', 'failure': None,
            'verdict': 'difference' if first else 'match', 'groups': list(MODES[mode]),
            'groups_not_compared': [] if mode == WITH else ['state'],
            'programs': [
                {'side': 'a', 'path': '/invented/reference', 'sha256': 'a' * 64,
                 'args': [], 'env': []},
                {'side': 'b', 'path': '/invented/candidate', 'sha256': 'b' * 64,
                 'args': ['--bios', '/invented/bios'], 'env': []}],
            'frames_requested': 10, 'frames_matched': differing[0] if differing else 10,
            'first_difference': first}
        self.edit_report(report)
        return Finished(1 if first else 0, json.dumps(report).encode())

    def __call__(self, label: str, args: list[str]) -> Finished:
        self.commands[label] = args
        if label in self.instead:
            return self.instead[label]
        name, mode, who = label.split('.')
        if who == 'judge':
            return self.report(name, mode)
        return Finished(0, print_rows(self.rows[name, mode, who]))

    def results(self) -> dict[str, Result]:
        return reuse.compare_all(ROMS, PROGRAMS, self)

    def scene(self, name: str) -> list[str]:
        return reuse.check_scene(name, ROMS[name], PROGRAMS, self)


class Programming(unittest.TestCase):
    def test_writes_are_in_order(self) -> None:
        for name, scene in SCENES.items():
            with self.subTest(name):
                times = [write[0] for write in [*reuse.SETUP, *scene.writes]]
                self.assertEqual(times, sorted(times))

    def test_cartridge(self) -> None:
        rom = reuse.cartridge(b'9' * 513, b'7' * 4)
        self.assertEqual(len(rom), 0x1000)
        self.assertEqual(struct.unpack_from('<8I', rom, 0x20), (
            0x200, 0x02000000, 0x02000000, 1024, 0x600, 0x02380000, 0x02380000, 512))
        self.assertEqual(struct.unpack_from('<2I', rom, 0x80), (0x800, 0x200))
        self.assertEqual(rom[0x200:0x600], b'9' * 513 + bytes(511))
        self.assertEqual(rom[0x600:0x604], b'7777')

    def test_table_ends_with_a_row_that_never_comes(self) -> None:
        self.assertTrue(reuse.table(SCENES['on']).endswith(struct.pack('<3I', 0xFFFFFFFF, 0, 0)))


class Comparison(unittest.TestCase):
    def test_match(self) -> None:
        fake = Invented()
        self.assertEqual(fake.results(), {name: Result(0, []) for name in SCENES})
        self.assertEqual(len(fake.commands), 6 * 2 * 3)

    def test_only_two_scenes_change_and_only_in_frame_4(self) -> None:
        for name, scene in SCENES.items():
            changed = [i for i in range(FRAMES) if scene.without_state[i] != scene.with_state[i]]
            self.assertEqual(changed, [4] if name in MOVED else [], name)

    def test_commands(self) -> None:
        fake = Invented()
        fake.scene('on')
        for mode, count in ((WITH, 17), (WITHOUT, 16)):
            judge, reference, candidate = (fake.commands[f'on.{mode}.{who}']
                                           for who in ('judge', *SIDES))
            groups = reference[reference.index('--hash') + 1].split(',')
            self.assertEqual(len(groups), count)
            self.assertEqual('state' in groups, mode == WITH)
            self.assertEqual('--columns' in judge, mode == WITHOUT)
            if mode == WITHOUT:
                self.assertEqual(judge[judge.index('--columns') + 1].split(','), groups)
            for args in (judge, reference, candidate):
                self.assertEqual(args[args.index('--frames') + 1], '10')
            self.assertNotIn('--bios', reference)
            self.assertEqual(candidate[-2:], ['--bios', '/invented/bios'])

    def candidate_shows(self, mode: str, pictures: Callable[[reuse.Scene], str]) -> None:
        """The candidate shows the other mode's pictures. Only the comparison in `mode` sees it."""
        fake = Invented()
        for name, scene in SCENES.items():
            for row, new in zip(fake.rows[name, mode, 'candidate'],
                                make_rows(mode, pictures(scene)), strict=True):
                row['fb_top'] = new['fb_top']
        self.assertEqual(fake.results(), {
            name: Result(1, [f'{mode}, frame 4: fb_top']) if name in MOVED else Result(0, [])
            for name in SCENES})

    def test_candidate_that_always_draws_again(self) -> None:
        self.candidate_shows(WITHOUT, lambda scene: scene.with_state)

    def test_candidate_that_ignores_the_save(self) -> None:
        self.candidate_shows(WITH, lambda scene: scene.without_state)

    def test_every_column_counts(self) -> None:
        for mode in MODES:
            for column in Invented().rows['on', mode, 'candidate'][9]:
                if column == 'frame':
                    continue
                with self.subTest(mode=mode, column=column):
                    fake = Invented()
                    row = fake.rows['on', mode, 'candidate'][9]
                    row[column] = '9' * len(row[column])
                    self.assertEqual(fake.scene('on'), [f'{mode}, frame 9: {column}'])

    def test_differences_after_the_first_are_listed(self) -> None:
        fake = Invented()
        for frame in (2, 7):
            fake.rows['on', WITH, 'candidate'][frame]['oam'] = '9' * 16
        self.assertEqual(fake.scene('on'), [f'{WITH}, frame {i}: oam' for i in (2, 7)])


class Refusal(unittest.TestCase):
    def refused(self, fake: Invented, name: str = 'on') -> None:
        with self.assertRaises(EvidenceError):
            fake.scene(name)

    def both(self, name: str, mode: str, frame: int, column: str, value: str) -> Invented:
        """The emulators still agree, so only the scene's own expectations can object."""
        fake = Invented()
        for side in SIDES:
            fake.rows[name, mode, side][frame][column] = value
        return fake

    def test_reference_without_the_change(self) -> None:
        for name in sorted(MOVED):
            old = Invented().rows[name, WITHOUT, 'reference'][4]['fb_top']
            self.refused(self.both(name, WITH, 4, 'fb_top', old), name)

    def test_reference_with_another_change(self) -> None:
        for name in SCENES:
            for column in ('fb_top', 'fb_bottom', 'mainram', 'arm9_ts'):
                for frame in (4, 5):
                    with self.subTest(name=name, column=column, frame=frame):
                        old = Invented().rows[name, WITH, 'reference'][frame][column]
                        self.refused(self.both(name, WITH, frame, column, '9' * len(old)), name)

    def test_reference_that_draws_nothing(self) -> None:
        fake = Invented()
        for mode in MODES:
            for side in SIDES:
                for row in fake.rows['geometry_off', mode, side]:
                    row['fb_top'] = '0' * 16
        self.refused(fake, 'geometry_off')

    def test_bad_tables(self) -> None:
        good = print_rows(make_rows(WITHOUT, SCENES['on'].without_state))
        lines = good.splitlines(keepends=True)
        reuse.parse(good, MODES[WITHOUT])
        reuse.parse(good + b'# final_state x=1\n', MODES[WITHOUT])
        first = invented('mainram', 0, 'A').encode()
        bad = {
            'empty': b'', 'cut': good[:-1], 'missing frame': b''.join(lines[:-1]),
            'unexpected footer': good + b'# final_state_bad\n',
            'extra frame': good + lines[-1], 'trailing text': good + b'done\n',
            'repeated frame': b''.join([*lines[:-1], lines[-2]]),
            'not ASCII': good.replace(b'one=1', b'one=\xff'),
            'version': good.replace(b'v1', b'v2', 1),
            'no firmware': good.replace(b'c' * 64, b'-'),
            'no start': good.replace(b' one=1 two=2', b''),
            'missing column': good.replace(b'\toam\t', b'\t'),
            'no value': good.replace(first, b'-'), 'empty value': good.replace(first, b''),
            'uppercase': good.replace(first, b'A' * 16),
            'hash of no data': good.replace(first, reuse.NO_DATA.encode())}
        for what, data in bad.items():
            with self.subTest(what):
                self.assertNotEqual(data, good)
                with self.assertRaises(EvidenceError):
                    reuse.parse(data, MODES[WITHOUT])
        with self.assertRaises(EvidenceError):
            reuse.parse(good, MODES[WITH])

    def test_no_data(self) -> None:
        rows = make_rows(WITHOUT, SCENES['on'].without_state)
        rows[0] |= {'audio_n': '0', 'audio': reuse.NO_DATA}
        with self.assertRaises(EvidenceError):
            reuse.parse(print_rows(rows), MODES[WITHOUT])
        rows[0]['audio_n'] = '1'
        with self.assertRaises(EvidenceError):
            reuse.parse(print_rows(rows), MODES[WITHOUT])
        for row in rows:
            row |= {'audio_n': '0', 'audio': reuse.NO_DATA}
        with self.assertRaises(EvidenceError):
            reuse.parse(print_rows(rows), MODES[WITHOUT])

    def test_failed_programs(self) -> None:
        for mode in MODES:
            for who in ('judge', *SIDES):
                for done in (Finished(3, b'{}'), Finished(-9, b''), Finished(0, b'')):
                    with self.subTest(mode=mode, who=who, done=done):
                        fake = Invented()
                        fake.instead[f'on.{mode}.{who}'] = done
                        self.refused(fake)

    def test_other_start(self) -> None:
        fake = Invented()
        rows = fake.rows['on', WITH, 'candidate']
        other = print_rows(rows).replace(b'two=2', b'two=3')
        fake.instead[f'on.{WITH}.candidate'] = Finished(0, other)
        self.refused(fake)

    def test_bad_reports(self) -> None:
        edits: dict[str, Any] = {
            'tool': 'judge bisect', 'protocol': 2, 'state': 'some.mln', 'failure': {'side': 'b'},
            'verdict': 'difference', 'groups': ['cpu'], 'groups_not_compared': ['io'],
            'programs': [], 'frames_requested': 9, 'frames_matched': 9,
            'first_difference': {'frame': 4, 'columns': []}}
        self.assertEqual(set(edits), set(json.loads(Invented().report('on', WITH).output)))
        for key, value in edits.items():
            with self.subTest(key):
                fake = Invented()
                fake.edit_report = lambda report: report.update({key: value})
                self.refused(fake)
                fake.edit_report = lambda report: report.pop(key)
                self.refused(fake)

    def test_single_missing_count(self) -> None:
        for column in ('audio_n', 'audioraw_n', 'events_n', 'arm9_insns_n', 'arm7_insns_n'):
            rows = make_rows(WITH, SCENES['on'].with_state)
            rows[5][column] = '0'
            with self.subTest(column), self.assertRaises(EvidenceError):
                reuse.parse(print_rows(rows), MODES[WITH])

    def test_repeated_or_boolean_protocol(self) -> None:
        report = Invented().report('on', WITH)
        for raw in [b'{"protocol":2,' + report.output.strip()[1:],
                    json.dumps(json.loads(report.output) | {'protocol': True}).encode()]:
            with self.subTest(raw):
                fake = Invented()
                fake.instead['on.with-state.judge'] = Finished(0, raw)
                self.refused(fake)

    def test_other_program(self) -> None:
        for side in (0, 1):
            fake = Invented()
            fake.edit_report = lambda report: report['programs'][side].update(sha256='d' * 64)
            self.refused(fake)

    def test_judge_disagrees_with_the_tables(self) -> None:
        match = Invented().report('on', WITH)
        fake = Invented()
        fake.rows['on', WITH, 'candidate'][6]['io'] = '9' * 16
        difference = fake.report('on', WITH)
        fake.instead[f'on.{WITH}.judge'] = match
        self.refused(fake)
        fake = Invented()
        fake.instead[f'on.{WITH}.judge'] = difference
        self.refused(fake)
        fake.instead[f'on.{WITH}.judge'] = Finished(1, match.output)
        self.refused(fake)

    def test_one_failure_does_not_hide_the_other_scenes(self) -> None:
        fake = Invented()
        fake.instead[f'on.{WITH}.judge'] = Finished(3, b'')
        fake.rows['both_off', WITH, 'candidate'][4]['fb_top'] = '9' * 16
        results = fake.results()
        self.assertEqual([result.status for result in results.values()], [3, 0, 0, 1, 0, 0])

    def test_missing_scene(self) -> None:
        with self.assertRaises(EvidenceError):
            reuse.compare_all({'on': ROMS['on']}, PROGRAMS, Invented())


class Processes(unittest.TestCase):
    def test_leave_completed_group_alone(self) -> None:
        from unittest.mock import patch
        with tempfile.TemporaryDirectory() as tmp, patch.object(reuse.os, 'killpg') as kill:
            done = reuse.launcher(Path(tmp))('one', [sys.executable, '-I', '-c', ''])
            self.assertEqual(done.status, 0)
            kill.assert_not_called()

    def test_launcher(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            execute = reuse.launcher(Path(tmp))
            python = [sys.executable, '-I', '-c']
            self.assertEqual(execute('a', [*python, 'print(5); raise SystemExit(4)']),
                             Finished(4, b'5\n'))
            with self.assertRaises(EvidenceError):
                execute('a', [*python, ''])         # its output already exists
            with self.assertRaises(EvidenceError):
                execute('b', [str(Path(tmp) / 'missing')])
            with self.assertRaises(EvidenceError):
                reuse.launcher(Path(tmp), 0.1)('c', [*python, 'import time; time.sleep(30)'])

    def test_existing_output_is_kept(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            for name in ('bios9.bin', 'bios7.bin', 'program'):
                (folder / name).write_bytes(b'')
            (folder / 'program').chmod(0o700)
            before = sorted(folder.iterdir())
            args = [f'--{option}={folder / "program"}'
                    for option in ('judge', 'reference', 'candidate')]
            with self.assertRaises(SystemExit) as stop, contextlib.redirect_stderr(io.StringIO()):
                reuse.main([*args, f'--bios={tmp}', f'--out={tmp}'])
            self.assertEqual(stop.exception.code, 2)
            self.assertEqual(sorted(folder.iterdir()), before)


if __name__ == '__main__':
    unittest.main()
