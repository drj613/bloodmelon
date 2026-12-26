#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compares when two emulators draw a 3D picture again and when they keep it. See README.md."""
import argparse
import contextlib
import hashlib
import json
import os
import re
import signal
import struct
import subprocess
import sys
import tempfile
from collections.abc import Callable
from pathlib import Path
from typing import NamedTuple

HERE = Path(__file__).resolve().parent
FRAMES = 10
SECONDS = 20        # the judge's limits. This script allows three times as long.

# ---- the programs

BASE9, BASE7 = 0x02000000, 0x02380000
DISPCNT, DISP3DCNT, CLEAR_COLOR = 0x04000000, 0x04000060, 0x04000350
VRAMCNT_A, POWCNT1 = 0x04000240, 0x04000304
# POWCNT1 with both screens on. Bit 2 is 3D rendering, bit 3 is 3D geometry.
ALL_ON, NO_GEOMETRY, NO_RENDERING, NO_3D = 0x820F, 0x8207, 0x820B, 0x8203
RED, GREEN = 0x001F, 0x03E0
BLUE_CLEAR, YELLOW_CLEAR = 0x3F1F7C00, 0x3F1F03FF

Write = tuple[int, int, int]        # frame << 16 | line, address, value


class Scene(NamedTuple):
    """Register writes, and the top screen of each frame. Equal letters are equal pictures."""
    writes: list[Write]
    without_state: str
    with_state: str


def at(frame: int, line: int, address: int, value: int) -> Write:
    return frame << 16 | line, address, value


def gx(frame: int, line: int, command: int, value: int) -> Write:
    return at(frame, line, 0x04000400 + command * 4, value)


def triangle(frame: int, line: int, color: int) -> list[Write]:
    """One opaque triangle, then SWAP_BUFFERS."""
    return [gx(frame, line, command, value) for command, value in (
        (0x29, 0x001F00C0), (0x2A, 0), (0x20, color), (0x40, 0),
        (0x24, 0x3E0 | 0x3E0 << 10), (0x24, 0x020 | 0x3E0 << 10), (0x24, 0x020 << 10),
        (0x41, 0), (0x50, 0))]


# BG0 shows the 3D picture. Both matrices are the identity and the viewport is the screen.
SETUP = [
    at(0, 0, POWCNT1, ALL_ON), at(0, 0, DISPCNT, 0x00010108),
    at(0, 0, DISP3DCNT, 0x0008), at(0, 0, CLEAR_COLOR, BLUE_CLEAR),
    gx(0, 0, 0x10, 0), gx(0, 0, 0x15, 0), gx(0, 0, 0x10, 2), gx(0, 0, 0x15, 0),
    gx(0, 0, 0x60, 0xBFFF0000), *triangle(0, 0, RED)]

# VBlank starts at line 192. A frame shows the picture drawn at the end of the frame before.
SCENES = {
    # Equal values at frame 3, then a swap, a clear color and a texture bank.
    'on': Scene(
        [at(3, 20, DISP3DCNT, 0x0008), at(3, 20, CLEAR_COLOR, BLUE_CLEAR),
         at(3, 20, POWCNT1, ALL_ON), *triangle(4, 20, GREEN),
         at(6, 20, CLEAR_COLOR, YELLOW_CLEAR), at(8, 20, VRAMCNT_A, 0x83)],
        'ABBBBCCDDD', 'ABBBBCCDDD'),
    'geometry_off': Scene(
        [at(3, 180, POWCNT1, NO_GEOMETRY), at(4, 200, POWCNT1, ALL_ON)],
        'ABBBBBBBBB', 'ABBBBBBBBB'),
    'rendering_off': Scene(
        [at(3, 180, POWCNT1, NO_RENDERING), at(3, 200, POWCNT1, ALL_ON)],
        'ABBBBCCCCC', 'ABBBACCCCC'),
    'both_off': Scene(
        [at(3, 180, POWCNT1, NO_3D), at(3, 200, POWCNT1, ALL_ON)],
        'ABBBBCCCCC', 'ABBBACCCCC'),
    # A swap has already asked for a new picture when geometry goes off.
    'off_after_swap': Scene(
        [*triangle(3, 20, GREEN),
         at(3, 200, POWCNT1, NO_GEOMETRY), at(4, 200, POWCNT1, ALL_ON)],
        'ABBBCCCCCC', 'ABBBCCCCCC'),
    # Each engine goes off and is on again before VBlank.
    'off_between': Scene(
        [at(3, 20, POWCNT1, NO_GEOMETRY), at(3, 150, POWCNT1, ALL_ON),
         at(6, 20, POWCNT1, NO_RENDERING), at(6, 150, POWCNT1, ALL_ON)],
        'ABBBBBBCCC', 'ABBBBBBCCC'),
}


class EvidenceError(Exception):
    """The run proves nothing, whether or not the emulators agree."""


def need(ok: bool, message: str) -> None:
    if not ok:
        raise EvidenceError(message)


def assemble(define: str, arch: str, cpu: str, base: int, folder: Path) -> bytes:
    obj, image = folder / f'{define}.o', folder / f'{define}.bin'
    for args in (
            ['clang', f'--target={arch}-none-eabi', f'-mcpu={cpu}', '-c', f'-D{define}',
             str(HERE / 'fixture.S'), '-o', str(obj)],
            ['ld.lld', f'-Ttext=0x{base:08x}', '-e', '_start', '--oformat=binary',
             str(obj), '-o', str(image)]):
        done = subprocess.run(args, stdin=subprocess.DEVNULL, capture_output=True, text=True,
                              errors='replace', timeout=30)
        need(done.returncode == 0, f'{args[0]} failed: {done.stderr.strip()[:600]}')
    return image.read_bytes()


def table(scene: Scene) -> bytes:
    rows = [*SETUP, *scene.writes, (0xFFFFFFFF, 0, 0)]
    return b''.join(struct.pack('<3I', *row) for row in rows)


def cartridge(arm9: bytes, arm7: bytes) -> bytes:
    """Only the header fields that a direct boot reads are filled."""
    arm9, arm7 = (code + bytes(-len(code) % 512) for code in (arm9, arm7))
    header = bytearray(0x200)
    header[:16] = b'REUSE'.ljust(12, b'\0') + b'####'
    struct.pack_into('<8I', header, 0x20, 0x200, BASE9, BASE9, len(arm9),
                     0x200 + len(arm9), BASE7, BASE7, len(arm7))
    struct.pack_into('<2I', header, 0x80, 0x200 + len(arm9) + len(arm7), 0x200)
    return (bytes(header) + arm9 + arm7).ljust(0x1000, b'\0')   # melonDS needs 4 KiB


def write_roms(folder: Path) -> dict[str, Path]:
    with tempfile.TemporaryDirectory() as tmp:
        arm9 = assemble('ARM9', 'armv5te', 'arm946e-s', BASE9, Path(tmp))
        arm7 = assemble('ARM7', 'armv4t', 'arm7tdmi', BASE7, Path(tmp))
    need(len(arm9) % 4 == 0 and struct.pack('<I', BASE9 + len(arm9)) in arm9,
         'the table is not at the end of the ARM9 code')
    folder.mkdir()
    roms = {name: folder / f'{name}.nds' for name in SCENES}
    for name, path in roms.items():
        path.write_bytes(cartridge(arm9 + table(SCENES[name]), arm7))
    return roms


# ---- the output of `run`, as tools/judge/PROTOCOL.md defines it

ALWAYS = 'frame nds_frame lag lines arm9_ts arm7_ts sys_ts'.split()
GROUPS = {name: [name] for name in (
    'cpu mainram swram wram7 itcm dtcm vram palette oam io fb audio audioraw state unsaved '
    'events insns').split()} | {
    'cpu': [f'{cpu}_{part}' for cpu in ('arm9', 'arm7')
            for part in ('r15', 'cpsr', 'regs', 'bank')],
    'fb': ['fb_top', 'fb_bottom'],
    'audio': ['audio_n', 'audio'],
    'audioraw': ['audioraw_n', 'audioraw'],
    'events': ['events_n', 'events'],
    'insns': ['arm9_insns_n', 'arm9_insns', 'arm7_insns_n', 'arm7_insns']}
WITH, WITHOUT = 'with-state', 'without-state'
MODES = {WITH: list(GROUPS), WITHOUT: [name for name in GROUPS if name != 'state']}
NO_DATA = 'ef46db3751d8e999'        # xxh64 of no data

Row = dict[str, str]


class Table(NamedTuple):
    start: list[str]
    rows: list[Row]


def value_pattern(column: str) -> str:
    if column in ALWAYS or column.endswith('_n'):
        return '[0-9]+'
    return '[0-9A-F]{8}' if column.endswith(('_r15', '_cpsr')) else '[0-9a-f]{16}'


def parse(data: bytes, groups: list[str]) -> Table:
    try:
        text = data.decode('ascii')
    except UnicodeDecodeError:
        raise EvidenceError('the output is not ASCII') from None
    need(text.endswith('\n'), 'the output is cut short')
    lines = text[:-1].split('\n')
    columns = ALWAYS + [column for group in groups for column in GROUPS[group]]
    need(len(lines) >= 4 and lines[0] == '# judge-run v1', 'the output is not judge-run v1')
    need(re.fullmatch('# firmware_sha256 [0-9a-f]{64}', lines[1]) is not None, 'no firmware hash')
    need(re.fullmatch(r'# start( [^\s=]+=\S*)+', lines[2]) is not None, 'no start values')
    need(lines[3] == '\t'.join(columns), 'wrong columns')
    body = lines[4:]
    if len(body) == FRAMES + 1 and re.fullmatch(r'# final_state \S.*', body[-1]):
        body.pop()
    need(len(body) == FRAMES, f'{len(body)} lines after the header, expected {FRAMES} frames')
    rows: list[Row] = []
    for frame, line in enumerate(body):
        values = line.split('\t')
        need(len(values) == len(columns), f'frame {frame} has {len(values)} values')
        row = dict(zip(columns, values))
        need(row['frame'] == str(frame), f'frame {frame} is numbered {row["frame"]}')
        for column, value in row.items():
            need(re.fullmatch(value_pattern(column), value) is not None,
                 f'frame {frame} has a bad {column}')
            # These six programs execute both CPUs, sound and video in every frame.
            need(value != NO_DATA, f'frame {frame} has no data in {column}')
            if column.endswith('_n'):
                need(bool(value.strip('0')), f'frame {frame} has an empty {column}')
        rows.append(row)
    return Table(lines[1:3], rows)


def differences(a: Table, b: Table) -> dict[int, list[str]]:
    """The common columns that differ, for each frame that has any."""
    found = {}
    for frame, (x, y) in enumerate(zip(a.rows, b.rows, strict=True)):
        columns = [column for column in x if column in y and x[column] != y[column]]
        if columns:
            found[frame] = columns
    return found


def letters(tables: list[Table]) -> list[str]:
    """One letter for each top screen, the same letter in all tables."""
    seen: dict[str, str] = {}
    return [''.join(seen.setdefault(row['fb_top'], chr(ord('A') + len(seen))) for row in t.rows)
            for t in tables]


# ---- one scene

class Programs(NamedTuple):
    judge: Path
    reference: Path
    candidate: Path
    bios: Path
    reference_sha256: str
    candidate_sha256: str


class Finished(NamedTuple):
    status: int
    output: bytes


Execute = Callable[[str, list[str]], Finished]      # label, command


def commands(programs: Programs, rom: Path, mode: str) -> dict[str, list[str]]:
    shared = ['--rom', str(rom), '--frames', str(FRAMES)]
    columns = ','.join(MODES[mode])
    judge = [str(programs.judge), 'compare', *shared,
             '--timeout-s', str(SECONDS), '--stall-s', str(SECONDS),
             '--a', str(programs.reference), '--b', str(programs.candidate),
             '--b-arg', '--bios', '--b-arg', str(programs.bios)]
    if mode == WITHOUT:
        judge += ['--columns', columns]
    run = ['run', *shared, '--hash', columns]
    return {'judge': judge, 'reference': [str(programs.reference), *run],
            'candidate': [str(programs.candidate), *run, '--bios', str(programs.bios)]}


def unique_members(pairs: list[tuple[str, object]]) -> dict[str, object]:
    members = dict(pairs)
    need(len(members) == len(pairs), 'the judge repeated a JSON key')
    return members


def check_report(done: Finished, mode: str, programs: Programs,
                 reference: Table, candidate: Table) -> None:
    """The report must name what ran, and agree with the tables of the separate runs."""
    need(done.status in (0, 1), f'the judge exited with status {done.status}')
    try:
        report = json.loads(done.output, object_pairs_hook=unique_members)
    except ValueError:
        raise EvidenceError('the judge wrote no JSON report') from None
    need(isinstance(report, dict), 'the judge report is not an object')
    found = differences(reference, candidate)
    first = None
    if found:
        frame = min(found)
        first = {'frame': frame, 'columns': [
            {'name': column, 'a': reference.rows[frame][column], 'b': candidate.rows[frame][column]}
            for column in found[frame]]}
    expected = {
        'tool': 'judge compare', 'protocol': 1, 'state': '', 'failure': None,
        'verdict': 'difference' if done.status else 'match',
        'groups': MODES[mode],
        'groups_not_compared': [name for name in GROUPS if name not in MODES[mode]],
        'programs': [
            {'side': 'a', 'path': str(programs.reference), 'sha256': programs.reference_sha256,
             'args': [], 'env': []},
            {'side': 'b', 'path': str(programs.candidate), 'sha256': programs.candidate_sha256,
             'args': ['--bios', str(programs.bios)], 'env': []}],
        'frames_requested': FRAMES,
        'frames_matched': min(found, default=FRAMES),
        'first_difference': first}
    for key, value in expected.items():
        need(key in report and type(report[key]) is type(value) and report[key] == value,
             f'the judge reports {key} {report.get(key)!r}, expected {value!r}')
    need(done.status == (1 if found else 0), 'the judge and the separate runs disagree')


def check_reference(scene: Scene, without: Table, with_: Table) -> None:
    """Saving may change nothing but the top screen, and only where the scene says so."""
    shown = letters([without, with_])
    need(shown == [scene.without_state, scene.with_state],
         f'the reference shows {shown}, expected {[scene.without_state, scene.with_state]}')
    expected = {frame: ['fb_top'] for frame in range(FRAMES)
                if scene.without_state[frame] != scene.with_state[frame]}
    changed = differences(without, with_)
    need(changed == expected, f'saving changes {changed} on the reference, expected {expected}')


def check_scene(name: str, rom: Path, programs: Programs, execute: Execute) -> list[str]:
    """Returns every difference between the two emulators, one line for each frame."""
    tables: dict[tuple[str, str], Table] = {}
    reports: dict[str, Finished] = {}
    for mode in MODES:
        for who, args in commands(programs, rom, mode).items():
            label = f'{name}.{mode}.{who}'
            done = execute(label, args)
            if who == 'judge':
                reports[mode] = done
                continue
            need(done.status == 0, f'{label} exited with status {done.status}')
            try:
                tables[mode, who] = parse(done.output, MODES[mode])
            except EvidenceError as error:
                raise EvidenceError(f'{label}: {error}') from None
    start = tables[WITH, 'reference'].start
    need(all(t.start == start for t in tables.values()), 'firmware or start values differ')
    lines = []
    for mode in MODES:
        pair = tables[mode, 'reference'], tables[mode, 'candidate']
        try:
            check_report(reports[mode], mode, programs, *pair)
        except EvidenceError as error:
            raise EvidenceError(f'{name}.{mode}.judge: {error}') from None
        lines += [f'{mode}, frame {frame}: {" ".join(columns)}'
                  for frame, columns in differences(*pair).items()]
    check_reference(SCENES[name], tables[WITHOUT, 'reference'], tables[WITH, 'reference'])
    return lines


# ---- all scenes

class Result(NamedTuple):
    status: int         # 0 match, 1 difference, 3 failure
    details: list[str]


def compare_all(roms: dict[str, Path], programs: Programs, execute: Execute) -> dict[str, Result]:
    need(list(roms) == list(SCENES), 'not all programs are present')
    results = {}
    for name, rom in roms.items():
        try:
            lines = check_scene(name, rom, programs, execute)
            results[name] = Result(1 if lines else 0, lines)
        except EvidenceError as error:
            results[name] = Result(3, [str(error)])
    return results


def launcher(folder: Path, seconds: float = 3 * SECONDS) -> Execute:
    """Runs commands one at a time and keeps their output in `folder`."""
    def execute(label: str, args: list[str]) -> Finished:
        output = folder / f'{label}.out'
        try:
            with open(output, 'xb') as out, open(folder / f'{label}.err', 'xb') as err:
                process = subprocess.Popen(
                    args, stdin=subprocess.DEVNULL, stdout=out, stderr=err, cwd=folder,
                    env=os.environ | {'LC_ALL': 'C'}, start_new_session=True)
                try:
                    status = process.wait(seconds)
                except BaseException:
                    if process.returncode is None:
                        with contextlib.suppress(ProcessLookupError, PermissionError):
                            os.killpg(process.pid, signal.SIGKILL)
                        process.wait()
                    raise
            return Finished(status, output.read_bytes())
        except subprocess.TimeoutExpired:
            raise EvidenceError(f'{label} ran for more than {seconds} s') from None
        except OSError as error:
            raise EvidenceError(f'{label}: {error}') from None
    return execute


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('judge', 'reference', 'candidate'):
        parser.add_argument(f'--{option}', type=Path, required=True, metavar='PROGRAM')
    parser.add_argument('--bios', type=Path, required=True, metavar='DIR',
                        help='bios9.bin and bios7.bin, for the candidate')
    parser.add_argument('--out', type=Path, required=True, metavar='NEW_DIR')
    args = parser.parse_args(argv)
    bios, out = args.bios.resolve(), args.out.resolve()
    inputs = {option: getattr(args, option).resolve()
              for option in ('judge', 'reference', 'candidate')}
    for option, path in inputs.items():
        if not path.is_file() or not os.access(path, os.X_OK):
            parser.error(f'--{option} is not a program')
    inputs |= {name: bios / name for name in ('bios9.bin', 'bios7.bin')}
    if not all(path.is_file() for path in inputs.values()):
        parser.error('--bios needs bios9.bin and bios7.bin')
    try:
        out.mkdir()
    except OSError as error:
        parser.error(f'--out must be a new directory: {error}')
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    try:
        roms = write_roms(out / 'roms')
        inputs |= {path.name: path for path in roms.values()}
        hashes = {name: sha256(path) for name, path in inputs.items()}
        programs = Programs(inputs['judge'], inputs['reference'], inputs['candidate'], bios,
                            hashes['reference'], hashes['candidate'])
        (out / 'runs').mkdir()
        results = compare_all(roms, programs, launcher(out / 'runs'))
        need(hashes == {name: sha256(path) for name, path in inputs.items()},
             'an input changed during the run')
        status = max(result.status for result in results.values())
        summary = {'status': status, 'sha256': hashes,
                   'scenes': {name: result._asdict() for name, result in results.items()}}
        (out / 'summary.json').write_text(json.dumps(summary, indent=1) + '\n')
    except (EvidenceError, OSError, subprocess.TimeoutExpired) as error:
        print(f'FAILURE: {error}', file=sys.stderr)
        return 3
    words = {0: 'MATCH', 1: 'DIFFERENCE', 3: 'FAILURE'}
    for name, result in results.items():
        print(words[result.status], name)
        for line in result.details:
            print(f'    {line}')
    print(f'{words[status]}: {len(results)} programs, with and without state. See {out}')
    return status


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
