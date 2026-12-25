#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Count the scheduler quirks that show in boundary streams.

A case is a stream written by `refcore quirks`, named after the quirk it forces;
the count of that quirk must not be zero in it.
"""
import argparse
import sys
from pathlib import Path

from streamdiff import A, CPU, DEPTH, KIND, TS7, TS9, Stream

QUIRKS = {
    'cancelled-fires': 'events cancelled by an earlier one of the same pass that still fired',
    'due-not-fired': 'events scheduled in a pass, already due, that did not fire in it',
    'dropped-schedule': 'ScheduleEvent calls dropped because the event was scheduled',
    'cpu-time-now': 'one-shot events scheduled in a pass with "now" other than its time',
    'halt-ignored': 'Halt(2) calls ignored because the CPU was halted',
    'late-timer': 'timer overflows handled after they happened',
    'late-3d': '3D catch-up calls that raised an interrupt, checked DMA or lifted a stall',
    'fifo-stall': 'DMA runs stopped because the 3D command FIFO was full',
    'cut-dma': 'events scheduled during a DMA run that pulled in the end of its turn',
    'sleep': 'scheduler passes in sleep mode, which move the timers without running them',
}
B, C, D = A + 1, A + 2, A + 3


def count(path):
    """(frames, {quirk: count}) of one stream."""
    stream = Stream(path)
    kind = {name: i for i, name in enumerate(stream.kinds)}
    found = dict.fromkeys(QUIRKS, 0)
    frames = 0
    in_pass = False
    gx_run = None   # depth of a 3D catch-up that has caused nothing yet
    dma_run = None  # depth of the DMA run being walked
    for r in stream.records():
        k = r[KIND]
        if gx_run is not None:
            if r[DEPTH] > gx_run:
                found['late-3d'] += 1
            gx_run = None
        if dma_run is not None and r[DEPTH] <= dma_run:
            dma_run = None
        if in_pass and r[DEPTH] == 0 and k != kind['Fire']:
            found['due-not-fired'] += len(due)
            in_pass = False
        if k == kind['Pass']:
            found['sleep'] += r[B]
            in_pass, time, mask = True, r[D] << 32 | r[C], r[A]
            due, cancelled, firing = set(), set(), 0
        elif k == kind['Fire'] and r[DEPTH] == 0 and in_pass:
            firing = r[A]
            found['cancelled-fires'] += firing in cancelled
            due.discard(firing)
        elif k == kind['Cancel']:
            if in_pass and r[B] and r[A] > firing and mask >> r[A] & 1:
                cancelled.add(r[A])
        elif k == kind['Schedule']:
            event, periodic, dropped = r[A] & 0xFF, r[A] >> 16 & 1, r[A] >> 17 & 1
            found['cut-dma'] += dma_run is not None and r[A] >> 18 & 1
            if dropped:
                found['dropped-schedule'] += 1
            elif in_pass:
                if (time - r[D]) & 0xFFFFFFFF < 0x80000000:
                    due.add(event)
                now = r[TS7] if r[CPU] else r[TS9] >> 1
                found['cpu-time-now'] += not periodic and now != time
        elif k == kind['Halt']:
            found['halt-ignored'] += r[D]
        elif k == kind['TimerOverflow']:
            found['late-timer'] += r[B] > 0
        elif k == kind['DMARun']:
            dma_run = r[DEPTH]
        elif k == kind['DMAStall']:
            found['fifo-stall'] += r[B]
        elif k == kind['GXRun']:
            gx_run = r[DEPTH]
        elif k == kind['Frame']:
            frames += 1
    if in_pass:
        found['due-not-fired'] += len(due)
    return frames, found


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--cases', help='directory written by `refcore quirks --dir`')
    p.add_argument('stream', nargs='*', help='recorded streams to count in')
    args = p.parse_args()
    ok = True
    if args.cases:
        for quirk in QUIRKS:
            _, found = count(Path(args.cases) / (quirk + '.stream'))
            ok = found[quirk] > 0 and ok
            print('case %-18s %d' % (quirk, found[quirk]))
    if args.stream:
        counts = [count(path) for path in args.stream]
        print('%-18s %s' % ('per stream', ' '.join('%9d' % (i + 1) for i in range(len(counts)))))
        print('%-18s %s' % ('frames', ' '.join('%9d' % f for f, _ in counts)))
        for quirk, meaning in QUIRKS.items():
            print('%-18s %s  %s' % (quirk, ' '.join('%9d' % c[quirk] for _, c in counts), meaning))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
