#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the oracle log of a refcore hooks build.

For every case: run with recording off and on (every hash must be equal), then
replay the log and compare its columns with the recording-off run. On the first
case, damage one value and one timestamp at a time and require that the replay
catches each, both with its own checks and, with --no-check, through the hashes.
"""
import argparse
import collections
import concurrent.futures
import shutil
import struct
import subprocess
import sys
from pathlib import Path

HEADER = struct.Struct('<8sIIQQQ')
REC = struct.Struct('<BBBBIQQ')
TURN, END, READ, WRITE, SET, RAMW, FRAME = range(1, 8)
NAMES = {TURN: 'turn', END: 'end', READ: 'read', WRITE: 'write', SET: 'set', RAMW: 'ramw', FRAME: 'frame'}
T_SET_TS = 8


def table(path):
    lines = [l.rstrip('\n').split('\t') for l in open(path) if not l.startswith('#')]
    return lines[0], [dict(zip(lines[0], r)) for r in lines[1:]]


def records(path):
    """(file offset, record) for every record of a log, read in pieces: a long one is gigabytes."""
    with open(path, 'rb') as f:
        f.seek(HEADER.size)
        off = HEADER.size
        while chunk := f.read(REC.size << 16):
            for rec in REC.iter_unpack(chunk):
                yield off, rec
                off += REC.size


def differences(reference, replayed):
    """(frame, column) pairs that differ, over the columns both have."""
    head_a, a = table(reference)
    head_b, b = table(replayed)
    cols = [c for c in head_a if c in head_b]
    if 'arm9_insns' not in cols or len(b) != len(a):
        raise SystemExit('oracle.py: %s has %d frames, %s has %d' % (reference, len(a), replayed, len(b)))
    return [(x['frame'], c) for x, y in zip(a, b) for c in cols if x[c] != y[c]]


class Case:
    def __init__(self, args, spec):
        state, _, inp = spec.partition(',')
        self.name = 'boot' if state == 'boot' else Path(state).name.split('.')[0]
        self.dir = Path(args.work) / self.name
        self.dir.mkdir(parents=True, exist_ok=True)
        self.args = args
        self.common = ['--rom', args.rom]
        if args.save:
            self.common += ['--save', args.save]
        if inp:
            self.common += ['--input', inp]
        self.frames = args.frames + (1 if state == 'boot' else 0)     # boot is frames 0 to N
        self.log = self.dir / 'oracle.log'
        if state == 'boot':
            self.state, self.start = [], ['--oracle-start', str(self.dir / 'start.mln')]
            self.replay_state = ['--state', str(self.dir / 'start.mln')]
        else:
            self.state, self.start = ['--state', state], []
            self.replay_state = ['--state', state]

    def refcore(self, *argv):
        return subprocess.run([self.args.bin, *argv], capture_output=True, text=True)

    def run(self, out, *extra):
        r = self.refcore('run', *self.common, *self.state, '--frames', str(self.frames),
                         '--hash', 'all,state,events,insns', '--final-state-hash', '--out', str(self.dir / out), *extra)
        if r.returncode:
            raise SystemExit('oracle.py: run failed on %s: %s' % (self.name, r.stderr.strip()))

    def replay(self, log, out, *extra):
        return self.refcore('replay', *self.common, *self.replay_state, '--frames', str(self.frames),
                            '--oracle', str(log), '--out', str(self.dir / out), *extra)

    def check(self):
        self.run('off.tsv')
        self.run('on.tsv', '--oracle', str(self.log), *self.start)
        same = (self.dir / 'off.tsv').read_bytes() == (self.dir / 'on.tsv').read_bytes()
        r = self.replay(self.log, 'replay.tsv')
        diff = differences(self.dir / 'off.tsv', self.dir / 'replay.tsv') if r.returncode == 0 else None
        kinds = collections.Counter(rec[0] for _, rec in records(self.log))
        text = 'exit %d: %s' % (r.returncode, r.stderr.strip()) if r.returncode else '%d differences' % len(diff)
        print('%-52s recording changes nothing: %-3s  replay of %d frames: %s' %
              (self.name, 'yes' if same else 'NO', self.frames, text))
        print('    %d bytes of log per frame; per frame: %s' %
              ((self.log.stat().st_size - HEADER.size) // self.frames,
               ', '.join('%s %.1f' % (NAMES[k], kinds[k] / self.frames) for k in sorted(kinds) if k != FRAME)))
        return same and diff == []

    def damaged(self, title, pick, change):
        """Change one record of the log and require that both kinds of replay notice."""
        with open(self.log, 'rb') as f:
            current = HEADER.unpack(f.read(HEADER.size))[3]
        for off, found in records(self.log):
            if found[0] == FRAME:
                current += 1
            elif current >= self.args.damage_frame and pick(found):
                break
        else:
            print('    %-44s no such record' % title)
            return False
        at, old, rec = current, list(found), list(found)
        change(rec)
        bad = self.dir / 'damaged.log'
        shutil.copyfile(self.log, bad)
        with open(bad, 'r+b') as f:
            f.seek(off)
            f.write(REC.pack(*rec))
        index = (off - HEADER.size) // REC.size
        print('  %s: record %d (frame %d, ARM%d), ts %d -> %d, val %X -> %X' %
              (title, index, at, 7 if old[1] else 9, old[5], rec[5], old[6], rec[6]))
        caught = True
        for label, extra in (('with checks', []), ('hashes only', ['--no-check'])):
            r = self.replay(bad, 'damaged.tsv', *extra)
            if r.returncode == 4:
                verdict = r.stderr.strip().replace('refcore: replay ', '')
            elif r.returncode == 0:
                insns = [x for x in differences(self.dir / 'off.tsv', self.dir / 'damaged.tsv')
                         if x[1].endswith('_insns')]
                if insns:
                    verdict = 'insns hash differs first at frame %s (%s)' % insns[0]
                elif label == 'hashes only' and title.startswith('check-only'):
                    # A field that replay only compares cannot show up in the hashes.
                    verdict = 'not caught, as expected: this field is only compared'
                else:
                    verdict, caught = 'NOT CAUGHT', False
            else:
                verdict = 'replay failed with exit %d: %s' % (r.returncode, r.stderr.strip())
                caught = False
            print('      %-12s %s' % (label, verdict))
        return caught


def bump(field, delta):
    def change(rec):
        rec[field] += delta
    return change


def flip(rec):
    rec[6] ^= 1


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--bin', required=True, help='refcore built with -DREFCORE_HOOKS=ON')
    p.add_argument('--rom', required=True)
    p.add_argument('--save')
    p.add_argument('--frames', type=int, default=60)
    p.add_argument('--work', required=True, help='directory for logs and outputs')
    p.add_argument('--jobs', type=int, default=1)
    p.add_argument('--damage-frame', type=int, default=2, help='damage the first matching record from this frame on')
    p.add_argument('--no-damage', action='store_true')
    p.add_argument('case', nargs='+', help="STATE[,INPUT] or boot[,INPUT] (direct boot, frames 0 to --frames)")
    args = p.parse_args()
    cases = [Case(args, c) for c in args.case]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        ok = all(list(pool.map(Case.check, cases)))
    if ok and not args.no_damage:
        first = cases[0]
        print('damage tests on %s:' % first.name)
        for title, pick, change in (
                ('one value read (a polled flag)', lambda r: r[0] == READ, flip),
                ('one value read (a 32-bit word)', lambda r: r[0] == READ and r[2] == 32 and r[6] > 0xFFFF, flip),
                ('one timestamp: a turn start that replay must set', lambda r: r[0] == TURN and r[3] & T_SET_TS,
                 bump(5, 2)),
                ('one timestamp: an ARM9 turn start to set', lambda r: r[0] == TURN and r[3] & T_SET_TS and r[1] == 0,
                 bump(5, 2)),
                ('one timestamp: where a slice ends', lambda r: r[0] == TURN, bump(6, 64)),
                ('check-only timestamp of one access', lambda r: r[0] == READ, bump(5, 1))):
            ok = first.damaged(title, pick, change) and ok
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
