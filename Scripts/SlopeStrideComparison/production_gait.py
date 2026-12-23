"""Compare saved ProductionGait captures to panel B, without running a job or changing a recording."""

import argparse
import csv
import hashlib
import math
import sys
from collections import Counter
from itertools import groupby
from pathlib import Path

from report import require

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'Out' / 'UnlockedIK'
HILLS = ('hillRun', 'hillWalk')
RAMPS = ('up', 'down')
PIVOTS = ('run', 'walk', 'walkrun', 'runwalk', 'stop')


def pairs(rows):
    rows = iter(rows)
    for i, left in enumerate(rows):
        pair = left, next(rows, {})
        for side, leg in enumerate(pair):
            require((leg.get('frame'), leg.get('side')) == (i, side), f'broken pair at {i}')
        yield pair


def courses(path, terrain=None):
    with path.open(encoding='utf-8-sig', newline='') as stream:
        reader = csv.DictReader(stream)

        def decode():
            for row in reader:
                if terrain:
                    mode, _, speed, pitch, _, panel = row.pop('trial').split('_')
                    if panel != '30':
                        continue
                    name = ('up' if int(pitch) > 0 else 'down') if int(pitch) else ('hillRun' if speed == '300' else 'hillWalk')
                    key = mode, name, 0
                    row['phase'] = row['sync']
                else:
                    if row.pop('panel', '1') != '1':
                        continue
                    key = row.pop('mode'), row.pop('scenario'), int(row.pop('take'))
                sample = {k: float(v) for k, v in row.items()}
                require(all(map(math.isfinite, sample.values())), f'nonfinite {path.name} line {reader.line_num}')
                yield key, sample

        for key, group in groupby(decode(), lambda item: item[0]):
            yield key, list(pairs(sample for _, sample in group))


def references(hz):
    data = {}
    with (OUT / 'references.csv').open(encoding='utf-8-sig', newline='') as index:
        for entry in csv.DictReader(index):
            if int(entry['hz']) != hz:
                continue
            path = ROOT / entry['path']
            require(hashlib.sha256(path.read_bytes()).hexdigest() == entry['sha256'], f'changed reference {path.name}')
            if path.name == 'pivot.csv' or path.stem.isdigit():
                for key, frames in courses(path, path.stem.isdigit()):
                    require(key not in data, f'duplicate reference {key}')
                    data[key] = frames
    require(len(data) == (22 if hz == 90 else 20), f'missing references at {hz} Hz')
    return data


def gap(game, bench, *fields):
    return max(abs(a[f] - b[f]) for a, b in zip(game, bench) for f in fields)


def classify(a, b, prev_a, prev_b, terrain):
    # Only current inputs, contact state and previous history gate a comparison.
    # Never gate it on the target or pelvis result of the frame being tested.
    if gap(a, b, 'phase') > 1e-5:
        return 'phase'
    if gap(a, b, 'scale') > 1e-5 or gap(a, b, 'x', 'cx', 'cy', 'cz', 'pre') > .001:
        return 'pose'
    if not (a[0]['applied'] and b[0]['applied']):
        return 'inactive'
    if gap(a, b, 'hit') or (terrain and gap(a, b, 'surfacez') > .001):
        return 'surface'
    if gap(a, b, 'hold') or (terrain and gap(a, b, 'anchored')):
        return 'contact'
    if not prev_a or gap(prev_a, prev_b, 'hold', 'applied', 'aimz', 'ballz') > .001:
        return 'history'
    if terrain and gap(prev_a, prev_b, 'ground', 'releasez', 'pelvisadjust', 'pelvisrequest') > .001:
        return 'history'
    return 'matched'


def metrics(frames):
    # Values from actual solved toes, regardless of eligibility for comparison.
    peak = Counter()
    for previous, current in zip(frames, frames[1:]):
        for field in ('pre', 'post', 'pelz', 'cx', 'ballx'):
            peak[field] = max(peak[field], gap(previous, current, field))
        for a, b in zip(previous, current):
            if all(x['hold'] and x['applied'] and x.get('anchored', x['hit']) for x in (a, b)):
                peak['slip'] = max(peak['slip'], math.hypot(a['ballx'] - b['ballx'], a['bally'] - b['bally']))
            if b['applied'] and b.get('clearance', True) and not b['hold']:
                peak['below'] = max(peak['below'], b.get('surfacez', 0.) - b['ballz'])
    return {f: round(peak[f], 6) for f in ('pre', 'post', 'pelz', 'cx', 'ballx', 'slip', 'below')}


def check_controls(frames, key, hz, foot_rate=25):
    # Check every frame, including those with no equivalent archived contact.
    peak = Counter()
    for i, pair in enumerate(frames):
        reset = key[1] == 'directions' and i == 6 * hz
        for side, leg in enumerate(pair):
            peak['xy'] = max(peak['xy'], math.hypot(leg['cx'] - leg['aimx'], leg['cy'] - leg['aimy']))
            if leg['applied'] and leg['clearance']:
                peak['side_hits'] += int(not leg['hit'])
                require(leg['desiredz'] >= leg['surfacez'] - .001, f'target below box {key} {i} {side}')
            if i:
                previous = leg['cz'] if reset else frames[i-1][side]['aimz']
                expected = previous + (leg['desiredz'] - previous) * foot_rate / hz
                peak['filter'] = max(peak['filter'], abs(leg['aimz'] - expected))
    require(peak['xy'] <= .001 and peak['filter'] <= .001, f'control error {key} {peak}')
    return peak


def ramp_error(frames, name, hz, pelvis_rate=20):
    # A 12 cm half-thick test box is centered at Z=2000. Advance its center-plane
    # reference independently of all animation and IK measurements.
    pitch = math.radians(30 if name == 'up' else -30)
    eye = 0.
    worst = 0.
    for i, (leg, _) in enumerate(frames):
        target = 2000 + 12 / math.cos(pitch) + leg['x'] * math.tan(pitch) + 174
        eye = eye + (target - eye) * (pelvis_rate / hz) if i else target
        if i >= hz:
            worst = max(worst, abs(eye - leg['viewz']))
    return worst


def compare(name, game, bench):
    result, errors = Counter(), Counter()
    terrain = name in HILLS + RAMPS
    for i, (a, b) in enumerate(zip(game, bench)):
        if not terrain:
            require(gap(a, b, 'input', 'vx', 'x', 'scale') < .00001, f'changed movement {name} frame {i}')
        reason = classify(a, b, game[i-1] if i else None, bench[i-1] if i else None, terrain)
        result[reason] += 1
        if reason == 'matched':
            for f in ('aimx', 'aimy', 'aimz', 'desiredz', 'direct', *(('controlshift', 'used') if terrain else ('pelz',))):
                errors[f] = max(errors[f], gap(a, b, f))
    result['game_only'] = max(0, len(game) - len(bench))
    result['bench_only'] = max(0, len(bench) - len(game))
    return result, errors


def run(hz, copies):
    refs = references(hz)
    profile = 'copies' if copies else 'game'
    seen = set()
    failures = []
    summary = []
    for key, game in courses(OUT / f'{profile}{hz}.csv'):
        mode, name, take = key
        require(key not in seen and game, f'duplicate or empty recording {key}')
        seen.add(key)
        bench = refs.get(key)
        row = dict(profile=profile, hz=hz, mode=mode, scenario=name, take=take, frames=len(game))
        row.update(metrics(game))
        row.update(check_controls(game, key, hz))
        legs = [leg for pair in game for leg in pair]
        row.update(eye=max(x['eye'] for x in legs), reachcm=max(x['reachcm'] for x in legs if x['grounded']),
                   suspended=sum(x['suspended'] for x, _ in game), crouch=max(x['crouch'] for x in legs))
        if name in RAMPS and mode == 'VR':
            require(len(game) == 4 * hz, f'incomplete ramp {key}')
            row['ramp_error'] = ramp_error(game, name, hz)
            if row['ramp_error'] > .1:
                failures.append((key, 'view reference', row['ramp_error']))
        if bench:
            counts, errors = compare(name, game, bench)
            row.update(counts)
            row.update({f'err_{k}': round(v, 8) for k, v in errors.items()})
            row.update({f'B_{k}': v for k, v in metrics(bench).items()})
            if name in PIVOTS + HILLS:
                # Only transient copies use the original bench clock. Retain all
                # out-of-phase frames in the saved-profile metrics above.
                if (copies and not counts['matched']) or (name in PIVOTS and len(game) != len(bench)):
                    failures.append((key, 'no matched window or incomplete reversal'))
                for field, diff in errors.items():
                    if diff > (.001 if field in ('direct', 'used', 'aimx', 'aimy') else .02):
                        failures.append((key, field, diff))
        summary.append(row)
        if key == ('VR', 'run', 0) and hz == 90:
            for index in (90, 92, 126, 232):
                for label, sequence in [(profile, game), ('B', bench)]:
                    prev, now = sequence[index-1][1], sequence[index][1]
                    print(label, index, 'phase', now['phase'], 'vx', now['vx'],
                          {f: round(abs(now[f]-prev[f]), 6) for f in ('cx', 'ballx', 'pelz', 'pre', 'post')})
    require(refs.keys() <= seen and len(seen) == (len(refs) if copies else 42), f'missing courses {refs.keys()-seen}')
    fields = dict.fromkeys(k for row in summary for k in row)
    with (OUT / f'{profile}Comparison{hz}.csv').open('w', encoding='utf-8', newline='') as out:
        writer = csv.DictWriter(out, fieldnames=fields)
        writer.writeheader()
        writer.writerows(summary)
    print(profile, hz, 'Hz', len(summary), 'courses', sum(x['frames'] for x in summary), 'frames')
    matched = sum(x.get('matched', 0) for x in summary)
    if not matched:
        print('No equivalent frames. Compare the separate --copies run to check the original bench timing.')
    print('matched', matched, 'eye', max(x['eye'] for x in summary),
          'reach cm', max(x['reachcm'] for x in summary), 'failures', failures)
    return bool(failures)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('hz', type=int, nargs='*', default=[90, 60])
    parser.add_argument('--copies', action='store_true', help='use the separate -BenchStrideCopies diagnostic recordings')
    options = parser.parse_args()
    sys.exit(int(any([run(rate, options.copies) for rate in options.hz])))
