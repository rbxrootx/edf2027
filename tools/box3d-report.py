"""Report native Box3D work from one EDF2027 run with --edf_debris_trace=true."""
import argparse
import math
import sys
from pathlib import Path

FIELDS = ('tick', 'active', 'awake', 'building', 'created', 'retired', 'hits', 'ground',
          'blasts', 'dropped', 'invalid', 'standing', 'steps')
LIMITS = {'active': 160, 'created': 80, 'standing': 48, 'steps': 4, 'blasts': 12}


def records(lines):
    for number, line in enumerate(lines, 1):
        _, marker, tail = line.partition('Box3D tick=')
        if not marker:
            continue
        pairs = dict(token.split('=', 1) for token in ('tick=' + tail).split() if '=' in token)
        try:
            entry = {key: int(pairs[key]) for key in FIELDS}
            entry['ms'] = float(pairs['ms'])
            if not all(v >= 0 and math.isfinite(v) for v in entry.values()):
                raise ValueError('negative or non-finite metric')
        except (KeyError, ValueError, OverflowError) as error:
            raise ValueError(f'invalid physics trace at line {number} ({error})') from error
        yield entry


def summarize(rows):
    if not rows:
        raise ValueError('no physics samples, enable --edf_debris_trace=true and collapse a building')
    costs = sorted(row['ms'] for row in rows if row['active'])
    peak = {key: max(r[key] for r in rows) for key in ('active', 'building', 'standing', 'steps')}
    peak['props'] = max(r['active'] - r['building'] for r in rows)
    total = {key: sum(r[key] for r in rows)
             for key in ('created', 'retired', 'hits', 'ground', 'blasts', 'dropped', 'invalid')}
    yield 'Peak counts   ' + ' '.join(f'{k}={v}' for k, v in peak.items())
    yield 'Event totals  ' + ' '.join(f'{k}={v}' for k, v in total.items())
    if costs:
        quantiles = [(p, costs[math.ceil(len(costs) * p / 100) - 1]) for p in (50, 95, 99)]
        times = ' '.join(f'p{p}={ms:.3f}' for p, ms in quantiles)
        yield f'Physics CPU   {len(costs)} active updates, {times} peak={costs[-1]:.3f} ms'


def check_range(rows):
    for row in rows:
        limits = dict(LIMITS, building=row['active'], awake=row['active'], ground=row['hits'])
        for key, limit in limits.items():
            if row[key] > limit:
                raise ValueError(f"tick {row['tick']} exceeds limit for {key} ({row[key]} > {limit})")
    if not any(r['building'] and r['standing'] for r in rows):
        raise ValueError('missing active sections near standing buildings')
    if not any(r['ground'] for r in rows):
        raise ValueError('missing hard ground impacts')
    if sum(r['blasts'] for r in rows) < 8 or any(r['dropped'] for r in rows):
        raise ValueError('expected at least eight applied explosions and no rejected impulses')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', type=Path, nargs='+', help='log files from one run in chronological order')
    parser.add_argument('--check-range', action='store_true', help='check the scripted box3d-range.cfg run')
    args = parser.parse_args()
    try:
        rows = []
        for path in args.logs:
            with path.open(encoding='utf-8', errors='replace') as stream:
                rows.extend(records(stream))
        for line in summarize(rows):
            print(line)
        if args.check_range:
            check_range(rows)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
