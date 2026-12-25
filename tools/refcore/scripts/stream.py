#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the boundary stream of a refcore hooks build.

For every case: run with recording off and on (every hash must be equal), record
without picture records and require the same stream less those records, join
the timers, DMA and sound to the stream, and report its size. On the first
case, damage the stream five ways and require that streamdiff.py names the
damaged record, and that the text it prints compares equal. Alter one call by
each joined device and require that its join names it. Then run `quirks`,
count the scheduler quirks in its cases and in the recorded streams, and join
the same three devices to each case. Then run `cases` and join each of its DMA
and timer cases to that device. Last, run `pictures` and join the three devices
to each of its cases.
"""
import argparse
import collections
import concurrent.futures
import itertools
import subprocess
import sys
import zlib
from pathlib import Path

from streamdiff import A, FROM, KIND, REC, TO, TS9, Stream

SCRIPTS = Path(__file__).resolve().parent
DEVICES = {'timers': 'Timer', 'dma': 'DMA', 'sound': 'SPU'}   # join's name: the stream's


def common(args):
    return ['--rom', args.rom] + (['--save', args.save] if args.save else [])


class Case:
    def __init__(self, args, spec):
        state, _, inp = spec.partition(',')
        self.name = 'boot' if state == 'boot' else Path(state).name.split('.')[0]
        self.dir = Path(args.work) / self.name
        self.dir.mkdir(parents=True, exist_ok=True)
        self.args = args
        self.common = common(args)
        if inp:
            self.common += ['--input', inp]
        self.stream = self.dir / 'stream.bin'
        if state == 'boot':
            self.state = []
            self.start = self.dir / 'start.mln'
        else:
            self.state = ['--state', state]
            self.start = Path(state)

    def refcore(self, *argv):
        return subprocess.run([self.args.bin, *argv], capture_output=True, text=True)

    def run(self, out, *extra):
        r = self.refcore('run', *self.common, *self.state, '--frames', str(self.args.frames),
                         '--hash', 'all,state,events,insns', '--final-state-hash', '--out', str(self.dir / out), *extra)
        if r.returncode:
            raise SystemExit('stream.py: run failed on %s: %s' % (self.name, r.stderr.strip()))

    def join(self, device, stream):
        return self.refcore('join', *self.common, '--state', str(self.start), '--stream', str(stream),
                            '--device', device)

    def size(self):
        """Bytes and records per frame, compressed bytes per frame, records per frame by kind."""
        stream = Stream(self.stream)
        kinds, total, packed = collections.Counter(), 0, 0
        deflate = zlib.compressobj(1)
        with open(self.stream, 'rb') as f:
            f.seek(stream.start)
            while chunk := f.read(REC.size << 16):
                kinds.update(chunk[0::REC.size])
                total += len(chunk)
                packed += len(deflate.compress(chunk))
        packed += len(deflate.flush())
        frames = self.args.frames
        return (total // frames, total // REC.size // frames, packed // frames,
                [(stream.kinds[k], n / frames) for k, n in kinds.most_common()])

    def check(self):
        self.run('off.tsv')
        start = [] if self.state else ['--stream-start', str(self.start)]
        self.run('on.tsv', '--stream', str(self.stream), *start)
        same = (self.dir / 'off.tsv').read_bytes() == (self.dir / 'on.tsv').read_bytes()
        bare = self.dir / 'bare.bin'
        self.run('bare.tsv', '--stream', str(bare), '--no-picture-records')
        left_out = all(a == b for a, b in itertools.zip_longest(without_pictures(Stream(self.stream)),
                                                               Stream(bare).records()))
        bare.unlink()
        size, records, packed, kinds = self.size()
        lines = ['%s: recording changes nothing over %d frames: %s' %
                 (self.name, self.args.frames, 'yes' if same else 'NO'),
                 '    a stream without picture records is this one without them: %s' % ('yes' if left_out else 'NO'),
                 '    %d bytes per frame (%d records), %d compressed' % (size, records, packed),
                 '    per frame: ' + ', '.join('%s %.0f' % k for k in kinds if k[1] >= 0.5)]
        ok = same and left_out
        for device in DEVICES:
            r = self.join(device, self.stream)
            ok = ok and r.returncode == 0
            lines.append('    ' + (r.stdout if r.returncode == 0 else
                                   'join %s failed, exit %d: %s' % (device, r.returncode, r.stderr)).strip())
        print('\n'.join(lines))
        return ok


def without_pictures(stream):
    first = stream.kinds.index('Pictures')
    return (r for r in stream.records() if r[KIND] < first)


def streamdiff(*argv):
    return subprocess.run([sys.executable, str(SCRIPTS / 'streamdiff.py'), *argv], capture_output=True, text=True)


def plants(case):
    """Damage one record at a time, each a different way."""
    stream = Stream(case.stream)
    frame_kind, write_kind = stream.kinds.index('Frame'), stream.kinds.index('Write')
    first, records, frame = 0, [], 0   # the third frame's records; `first` come before them
    for r in stream.records():
        if frame < 2:
            first += 1
        else:
            records.append(r)
        frame += r[KIND] == frame_kind
        if frame == 3:
            break
    with open(case.stream, 'rb') as f:
        intact = f.read(stream.start + first * REC.size)

    def first_index(wanted):
        return next(i for i, r in enumerate(records) if wanted(i, r))

    def differs_from_next(i, r):
        return r != records[i + 1]

    def lost(rs, i):
        del rs[i]

    def swapped(rs, i):
        rs[i], rs[i + 1] = rs[i + 1], rs[i]

    def altered(rs, i):
        rs[i] = rs[i][:-1] + (rs[i][-1] ^ 1,)

    def wrong_device(rs, i):
        rs[i] = rs[i][:TO] + (rs[i][TO] ^ 1,) + rs[i][TO + 1:]

    def wrong_time(rs, i):
        rs[i] = rs[i][:TS9] + (rs[i][TS9] + 1,) + rs[i][TS9 + 1:]

    def wrong_argument(rs, i):
        rs[i] = rs[i][:A] + (rs[i][A] ^ 1,) + rs[i][A + 1:]

    bad = case.dir / 'damaged.bin'

    def write_damaged(damage, i):
        damaged = list(records)
        damage(damaged, i)
        with open(bad, 'wb') as f:
            f.write(intact)
            f.write(b''.join(REC.pack(*r) for r in damaged))

    ok = True
    for title, damage, i in (
            ('lost', lost, first_index(differs_from_next)),
            ('swapped', swapped, 100 + next(i for i in range(len(records) - 101)
                                            if differs_from_next(100 + i, records[100 + i]))),
            ('altered value', altered, first_index(lambda i, r: i > 200 and r[KIND] == write_kind)),
            ('wrong device', wrong_device, first_index(lambda i, r: i > 300 and r[KIND] == write_kind)),
            ('wrong time', wrong_time, 400)):
        write_damaged(damage, i)
        r = streamdiff(str(case.stream), str(bad))
        caught = r.returncode == 1 and r.stdout.startswith('first difference at record %d ' % (first + i))
        ok = ok and caught
        print('  planted %-13s at record %d: %s' %
              (title, first + i, 'named' if caught else 'NOT NAMED: ' + (r.stdout + r.stderr)[:400]))

    for device, name in DEVICES.items():
        tag = stream.tags.index(name)
        i = first_index(lambda i, r: r[FROM] == tag and r[TO] != tag)
        write_damaged(wrong_argument, i)
        r = case.join(device, bad)
        caught = r.returncode == 4 and 'differs at record %d ' % (first + i) in r.stderr
        ok = ok and caught
        print('  altered call by %-6s at record %d: %s' %
              (device, first + i, 'named' if caught else 'NOT NAMED: ' + (r.stdout + r.stderr)[:400]))

    text = case.dir / 'timer.txt'
    r = streamdiff('--tag', 'Timer', str(case.stream))
    text.write_text(r.stdout)
    r = streamdiff('--tag', 'Timer', str(case.stream), str(text))
    print('  the Timer records as text against the stream: %s' % (r.stdout + r.stderr).strip())
    return ok and r.returncode == 0


def construct(args, command):
    """The streams of `refcore quirks` or `refcore cases`."""
    out = Path(args.work) / command
    r = subprocess.run([args.bin, command, *common(args), '--dir', str(out)], capture_output=True, text=True)
    if r.returncode:
        raise SystemExit('stream.py: %s failed: %s' % (command, r.stderr.strip()))
    return sorted(out.glob('*.stream'))


def joins(args, command, pairs):
    """Join each (stream, device) pair; True if every one is as recorded."""
    def join(pair):
        stream, device = pair
        r = subprocess.run([args.bin, 'join', *common(args), '--stream', str(stream), '--device', device],
                           capture_output=True, text=True)
        return '%s %s: %s' % (stream.stem, device, r.stderr.strip()) if r.returncode else None

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        failed = [f for f in pool.map(join, pairs) if f]
    print('%d joins of the `%s` cases: %s' % (len(pairs), command, '\n'.join(failed) or 'all as recorded'))
    return not failed


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--bin', required=True, help='refcore built with -DREFCORE_HOOKS=ON')
    p.add_argument('--rom', required=True)
    p.add_argument('--save')
    p.add_argument('--frames', type=int, default=60)
    p.add_argument('--work', required=True, help='directory for streams and outputs')
    p.add_argument('--jobs', type=int, default=1)
    p.add_argument('case', nargs='+', help="STATE[,INPUT] or boot[,INPUT] (direct boot)")
    args = p.parse_args()
    cases = [Case(args, c) for c in args.case]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        ok = all(list(pool.map(Case.check, cases)))
    print('damage tests on %s:' % cases[0].name)
    ok = plants(cases[0]) and ok
    quirks = construct(args, 'quirks')
    print('scheduler quirks; streams %s' % ', '.join('%d = %s' % (i + 1, c.name) for i, c in enumerate(cases)))
    r = subprocess.run([sys.executable, str(SCRIPTS / 'quirks.py'), '--cases', str(quirks[0].parent),
                        *[str(c.stream) for c in cases]])
    ok = ok and r.returncode == 0
    ok = joins(args, 'quirks', [(stream, device) for stream in quirks for device in DEVICES]) and ok
    ok = joins(args, 'cases', [(stream, 'timers' if stream.stem.startswith('timer-') else 'dma')
                               for stream in construct(args, 'cases')]) and ok
    ok = joins(args, 'pictures', [(stream, device) for stream in construct(args, 'pictures')
                                  for device in DEVICES]) and ok
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
