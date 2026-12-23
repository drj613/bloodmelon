#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run each savestate in separate processes and require byte-identical output.

For every state: the first --bin runs twice, the second time with a non-zero
heap pattern (MALLOC_PERTURB_); every further --bin runs once. All TSV outputs,
including the final savestate hash, must match the first byte for byte. With
--threaded, one more run of the first binary uses the threaded renderer and is
compared column by column (it has no whole-state hash).

At most --jobs refcore processes run at once.
"""
import argparse
import concurrent.futures
import hashlib
import os
import subprocess
import sys
from pathlib import Path


def parse_args():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--bin', action='append', required=True, metavar='LABEL=PATH', help='refcore build (repeatable)')
    ap.add_argument('--rom', required=True)
    ap.add_argument('--save')
    ap.add_argument('--input')
    ap.add_argument('--frames', type=int, default=60)
    ap.add_argument('--hash', default='all,state', help='refcore --hash groups (default: %(default)s)')
    ap.add_argument('--perturb', type=int, default=85, help='MALLOC_PERTURB_ value of the second run')
    ap.add_argument('--threaded', action='store_true', help='also compare the threaded renderer')
    ap.add_argument('--jobs', type=int, default=3)
    ap.add_argument('--work', required=True, help='directory for the TSV outputs')
    ap.add_argument('--out', required=True, help='markdown table to write')
    ap.add_argument('--keep', action='store_true', help='keep TSV outputs of passing states')
    ap.add_argument('states', nargs='+', help='savestate files')
    return ap.parse_args()


def table_of(path):
    """Header names and rows of a run TSV, without comment lines."""
    lines = [l.rstrip('\n').split('\t') for l in open(path) if not l.startswith('#')]
    return lines[0], lines[1:]


def first_difference(a, b):
    """Where two TSVs first differ, over the columns they share."""
    ha, ra = table_of(a)
    hb, rb = table_of(b)
    if len(ra) != len(rb):
        return f'{len(ra)} against {len(rb)} frames'
    shared = [(n, i, hb.index(n)) for i, n in enumerate(ha) if n in hb]
    for x, y in zip(ra, rb):
        cols = [n for n, i, j in shared if x[i] != y[j]]
        if cols:
            return f'frame {x[0]}: ' + ','.join(cols)
    return None


def main():
    args = parse_args()
    bins = [b.split('=', 1) for b in args.bin]
    if any(len(b) != 2 for b in bins):
        sys.exit('--bin takes LABEL=PATH')
    work = Path(args.work)
    work.mkdir(parents=True, exist_ok=True)

    base = ['run', '--rom', args.rom, '--frames', str(args.frames), '--final-state-hash']
    if args.save:
        base += ['--save', args.save]
    if args.input:
        base += ['--input', args.input]
    threaded_hash = 'all'

    # (label, binary, extra arguments, extra environment, comparison)
    plan = [(bins[0][0], bins[0][1], ['--hash', args.hash], {}, 'bytes'),
            (bins[0][0] + '-perturbed', bins[0][1], ['--hash', args.hash], {'MALLOC_PERTURB_': str(args.perturb)}, 'bytes')]
    plan += [(label, path, ['--hash', args.hash], {}, 'bytes') for label, path in bins[1:]]
    if args.threaded:
        plan.append((bins[0][0] + '-threaded', bins[0][1], ['--hash', threaded_hash, '--threaded-3d'], {}, 'columns'))

    def one_state(state):
        name = Path(state).name.split('.')[0]
        result = {'name': name, 'problems': [], 'digest': '-', 'final': '-', 'frames': 0}
        outputs = []
        for label, path, extra, env, how in plan:
            tsv = work / f'{name}.{label}.tsv'
            proc = subprocess.run([path, *base, '--state', state, '--out', str(tsv), *extra],
                                  env={**os.environ, **env}, capture_output=True, text=True, errors='replace')
            if proc.returncode:
                reason = (proc.stderr.strip().splitlines() or ['no message'])[-1]
                reason = reason.replace(state, name)
                result['problems'].append(f'{label}: exit {proc.returncode}: {reason}')
                continue
            outputs.append((label, tsv, how))
            frames = len(table_of(tsv)[1])
            if frames != args.frames:
                result['problems'].append(f'{label}: {frames} of {args.frames} frames')

        if outputs and outputs[0][0] == bins[0][0]:
            ref = outputs[0][1]
            data = ref.read_bytes()
            result['digest'] = hashlib.sha256(data).hexdigest()
            result['frames'] = len(table_of(ref)[1])
            for line in data.decode().splitlines():
                if line.startswith('# final_state'):
                    result['final'] = line.split('\t')[1]
            for label, tsv, how in outputs[1:]:
                if how == 'bytes' and tsv.read_bytes() == data:
                    continue
                where = first_difference(ref, tsv)
                if how == 'bytes':
                    result['problems'].append(f'{label} differs ({where or "outside the frame rows, e.g. final state"})')
                elif where:
                    result['problems'].append(f'{label} differs ({where})')
        if not result['problems'] and not args.keep:
            for _, tsv, _ in outputs:
                tsv.unlink()
        print(('ok   ' if not result['problems'] else 'FAIL ') + name +
              ('' if not result['problems'] else ': ' + '; '.join(result['problems'])), flush=True)
        return result

    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        results = list(pool.map(one_state, args.states))

    failed = [r for r in results if r['problems']]
    runs = ', '.join(label for label, *_ in plan)
    with open(args.out, 'w') as f:
        f.write(f'# Determinism: {len(results)} states, {args.frames} frames\n\n')
        f.write(f'Runs per state, each in its own process: {runs}. Hash groups: `{args.hash}`'
                + (f' (threaded run: `{threaded_hash}`)' if args.threaded else '') + '.\n\n')
        f.write(f'Passed: {len(results) - len(failed)} of {len(results)}. '
                '"output sha256" is of the first run\'s TSV, which every other run matched.\n\n')
        f.write('| state | result | frames | output sha256 | final state xxh64 |\n|---|---|---|---|---|\n')
        for r in results:
            verdict = 'identical' if not r['problems'] else 'FAIL: ' + '; '.join(r['problems']).replace('|', '/')
            f.write(f"| {r['name']} | {verdict} | {r['frames']} | {r['digest']} | {r['final']} |\n")
    print(f'{len(results) - len(failed)}/{len(results)} passed; table in {args.out}')
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
