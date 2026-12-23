#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Interleaved `refcore bench` runs with medians, spread and machine load.

Runs go one at a time in the order repeat, state, build, rotating the build
order each repeat, so that drifting machine load hits all of them alike. Ratios
between builds are taken per repeat (adjacent runs), then the median of those.
"""
import argparse
import json
import os
import platform
import shlex
import statistics
import subprocess
import sys
import time
from pathlib import Path

METRICS = ['wall_s', 'user_s', 'instructions_per_frame', 'cycles_per_frame', 'ipc', 'avg_ghz',
           'fps_wall', 'startup_ms', 'state_load_ms', 'peak_rss_kb', 'pss_kb_end']
RATIOS = ['instructions_per_frame', 'cycles_per_frame', 'user_s']


def summary(values):
    mid = statistics.median(values)
    return {'median': mid, 'min': min(values), 'max': max(values),
            'spread_pct': round(100 * (max(values) - min(values)) / mid, 2) if mid else 0}


def machine():
    cpu = ''
    try:
        for line in open('/proc/cpuinfo'):
            if line.startswith('model name'):
                cpu = line.split(':', 1)[1].strip()
                break
    except OSError:
        pass
    return {'cpu': cpu, 'threads': os.cpu_count(), 'kernel': platform.release()}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--bin', action='append', required=True, metavar='LABEL=PATH [ARGS]',
                    help="build to measure, optionally with extra refcore options, e.g. 'mt=./refcore --threaded-3d'")
    ap.add_argument('--rom', required=True)
    ap.add_argument('--save')
    ap.add_argument('--input')
    ap.add_argument('--state', action='append', required=True)
    ap.add_argument('--frames', type=int, default=300)
    ap.add_argument('--warmup', type=int, default=60)
    ap.add_argument('--repeats', type=int, default=5)
    ap.add_argument('--out', required=True, help='JSON to write')
    args = ap.parse_args()

    builds = []
    for spec in args.bin:
        label, sep, rest = spec.partition('=')
        if not sep or not rest:
            sys.exit('--bin takes LABEL=PATH [ARGS]')
        parts = shlex.split(rest)
        builds.append((label, parts[0], parts[1:]))

    base = ['bench', '--rom', args.rom, '--frames', str(args.frames), '--warmup', str(args.warmup)]
    if args.save:
        base += ['--save', args.save]
    if args.input:
        base += ['--input', args.input]

    runs = []
    started = time.strftime('%Y-%m-%dT%H:%M:%S%z')
    load_start = os.getloadavg()
    for repeat in range(args.repeats):
        for state in args.state:
            order = builds[repeat % len(builds):] + builds[:repeat % len(builds)]
            for label, path, extra in order:
                proc = subprocess.run([path, *base, '--state', state, *extra], capture_output=True, text=True)
                if proc.returncode:
                    sys.exit(f'{label} failed on {Path(state).name}: {proc.stderr.strip()}')
                run = json.loads(proc.stdout)
                run.update(build=label, repeat=repeat)
                runs.append(run)
                print(f"repeat {repeat} {label} {Path(state).name.split('.')[0]}: "
                      f"{run['fps_wall']:.1f} fps, load {run['loadavg_after'][0]:.1f}", flush=True)

    results = {}
    for state in args.state:
        name = Path(state).name
        per_build = {}
        for label, *_ in builds:
            mine = sorted((r for r in runs if r['state'] == name and r['build'] == label), key=lambda r: r['repeat'])
            per_build[label] = {m: summary([r[m] for r in mine]) for m in METRICS if m in mine[0]}
        ratios = {}
        first = builds[0][0]
        for label, *_ in builds[1:]:
            ratios[f'{label}/{first}'] = {}
            for m in RATIOS:
                pairs = []
                for i in range(args.repeats):
                    pick = {r['build']: r for r in runs if r['state'] == name and r['repeat'] == i}
                    if m in pick[first] and pick[first][m]:
                        pairs.append(pick[label][m] / pick[first][m])
                if pairs:
                    ratios[f'{label}/{first}'][m] = {k: round(v, 4) for k, v in summary(pairs).items()}
        results[name] = {'builds': per_build, 'ratios': ratios}

    loads = [r['loadavg_after'][0] for r in runs]
    report = {
        'started': started,
        'machine': machine(),
        'load_1min': {'start': load_start[0], 'min_during': min(loads), 'max_during': max(loads),
                      'end': os.getloadavg()[0]},
        'frames': args.frames, 'warmup_frames': args.warmup, 'repeats': args.repeats,
        'builds': [{'label': l, 'args': e} for l, _, e in builds],
        'states': results,
        'runs': runs,
    }
    Path(args.out).write_text(json.dumps(report, indent=1) + '\n')

    for name, data in results.items():
        print(name)
        for label, m in data['builds'].items():
            print(f"  {label}: " + ', '.join(
                f"{k} {m[k]['median']:.4g} ({m[k]['spread_pct']}%)"
                for k in ('instructions_per_frame', 'cycles_per_frame', 'fps_wall', 'peak_rss_kb') if k in m))
        for pair, r in data['ratios'].items():
            print(f"  {pair}: " + ', '.join(f"{k} x{v['median']} [{v['min']}-{v['max']}]" for k, v in r.items()))


if __name__ == '__main__':
    main()
