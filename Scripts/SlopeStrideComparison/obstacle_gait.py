"""Compare saved ProductionGait captures at both rates. --unchanged runs the negative control."""

import argparse
import csv
import hashlib

from production_gait import HILLS, OUT, RAMPS, check_controls, courses, gap, ramp_error, require

RESULTS = OUT.parent / 'ObstacleLegIK'
ORIGINAL = {
    60: 'e76684c3ff4a5c819a64372bc832ae588210dd3f827b13845690bbfa107db949',
    90: 'ce1ab915da63abef1fc9824d59890b2c9a16ce38b40284fa3ecd115f1361b73e',
}
INPUTS = 'hz input x y vx vy phase scale grade stride crouch grounded direct'.split()
CAMERA = 'rootz orbitz cameraz collision'.split()
SHARED = CAMERA + ['pelz', 'viewz', 'eye', 'used']


def validate(key, hz, original, frames, before):
    mode, name, take = key
    require(len(frames) == len(original), f'incomplete course {key} at {hz} Hz')
    require(original[0][0].keys() <= frames[0][0].keys(), f'missing columns {key}')
    fields = original[0][0].keys() if before else INPUTS
    error = max(gap(a, b, *fields) for a, b in zip(original, frames))
    require(error <= .00001, f'changed {"baseline" if before else "inputs"} {key} at {hz} Hz, error {error}')
    for left, right in frames:
        require(left['hz'] == right['hz'] == hz and left['collision'] in (0, 1)
                and all(left[f] == right[f] for f in SHARED), f'inconsistent pair {key} frame {left["frame"]}')
    return dict(hz=hz, mode=mode, scenario=name, take=take, frames=len(frames),
                capture='Before' if before else 'After', reference_error=error)


def check_motion(key, hz, frames, before, orbit_offset):
    mode, name, _ = key
    legs = [leg for pair in frames for leg in pair if leg['grounded']]
    require(all(leg['sweeps'] == 1 for leg in legs), f'wrong sweep count {key}')
    checks = check_controls(frames, key, hz, 25 if before else 20)
    checks.update(reachcm=max(leg['reachcm'] for leg in legs), eye=max(a['eye'] for a, _ in frames))
    require(checks['reachcm'] <= .01 and checks['eye'] <= .02, f'reach or alignment {key} {checks}')
    if mode == 'VR' and name in RAMPS:
        checks['ramp_error'] = ramp_error(frames, name, hz, 20 if before else 17)
        require(checks['ramp_error'] <= .1, f'ramp reference {key} {checks}')
    if mode == 'Flat':
        # Compare with the original boom offset. Camera pitch is zero on these courses.
        checks['orbit_error'] = max(abs(a['orbitz'] - a['rootz'] - orbit_offset) for a, _ in frames)
        checks['camera_error'] = max((abs(a['cameraz'] - a['orbitz']) for a, _ in frames if not a['collision']), default=0.)
        checks['collisions'] = sum(a['collision'] for a, _ in frames)
        require(max(checks['orbit_error'], checks['camera_error']) <= .02
                and any(a['cameraz'] != frames[0][0]['cameraz'] for a, _ in frames),
                f'bad camera {key} {checks}')
    return checks


def segments(name, frames):
    # Each index denotes the later frame, including at a section boundary.
    yield 'all', range(1, len(frames))
    if name not in HILLS:
        return
    grade = next(i for i, (a, _) in enumerate(frames) if abs(a['grade'] - 5) < .001)
    yield 'obstacles', range(1, grade)
    yield 'grades', range(grade, len(frames))
    for x in ((1672, 1447) if name == 'hillWalk' else (1416,)):
        ids = [i for i, (a, _) in enumerate(frames) if abs(a['x'] - x) <= 20]
        require(ids and ids[0] > 0 and ids[-1] < grade - 1, f'incomplete window {name} {x}')
        yield x, ids


def peaks(frames, ids):
    result = {}
    for field in ('pelz', 'post', 'pre', 'direct', 'used', 'viewz', 'rootz', 'orbitz', 'cameraz'):
        result[field], index = max((gap(frames[i-1], frames[i], field), i) for i in ids)
        if field in ('pelz', 'post'):
            result[field + '_frame'] = index
            result[field + '_x'] = frames[index][0]['x']
    # The swept box can touch an edge ahead of the toe. This is not penetration depth.
    result['sole_lag'] = max((max(0., leg['surfacez'] - leg['ballz'])
                              for i in ids for leg in frames[i] if leg['clearance']), default=0.)
    return result


def compare(hz, unchanged, checks, rows):
    path = OUT / f'game{hz}.csv'
    require(hashlib.sha256(path.read_bytes()).hexdigest() == ORIGINAL[hz], f'changed original {path}')
    streams = [courses(path), courses(RESULTS / 'Before' / path.name)]
    if not unchanged:
        streams.append(courses(RESULTS / 'After' / path.name))
    seen = set()
    for batch in zip(*streams, strict=True):
        key, original = batch[0]
        mode, name, take = key
        require(key not in seen and all(k == key for k, _ in batch), f'duplicate or mismatched course {key}')
        seen.add(key)
        before, candidate = batch[1][1], batch[-1][1]
        orbit_offset = before[0][0]['orbitz'] - before[0][0]['rootz']
        for i, (_, frames) in enumerate(batch[1:]):
            check = validate(key, hz, original, frames, i == 0)
            try:
                check.update(check_motion(key, hz, frames, i == 0, orbit_offset))
            except ValueError as exc:
                check['failure'] = str(exc)
                print(hz, check['capture'], 'failed', exc)
            checks.append(check)
        # Preserve the original deltas. Only camera channels come from the instrumented replay.
        for pair, replay in zip(original, before):
            for leg, sample in zip(pair, replay):
                leg.update({f: sample[f] for f in CAMERA})
        for segment, ids in segments(name, original):
            old, new = peaks(original, ids), peaks(candidate, ids)
            row = dict(hz=hz, mode=mode, scenario=name, take=take, segment=segment, first=ids[0], last=ids[-1])
            if mode == 'Flat' and segment == 1672:
                # Positive rise after the original drop, over the same remaining frames in both runs.
                for values, frames in ((old, original), (new, candidate)):
                    values['rebound'] = max((max(0., frames[i][0]['pelz'] - frames[i-1][0]['pelz'])
                                             for i in ids if i > old['pelz_frame']), default=0.)
            if mode == 'Flat' and segment in (1672, 1416):
                row['pelvis_pass'] = new['pelz'] <= old['pelz'] * (.5 if segment == 1672 else .8)
                row['knee_pass'] = new['post'] < old['post']
                print(hz, name, segment, 'pelvis', old['pelz'], new['pelz'], row['pelvis_pass'],
                      'knee', old['post'], new['post'], row['knee_pass'])
            row['increased_peaks'] = ' '.join(f for f in old if not f.endswith(('_x', '_frame')) and new[f] > old[f])
            for field in old:
                row['before_' + field] = old[field]
                row['after_' + field] = new[field]
            rows.append(row)
    require(len(seen) == 42, f'incomplete {hz} Hz recording')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--unchanged', action='store_true')
    unchanged = parser.parse_args().unchanged
    checks, rows = [], []
    for hz in ORIGINAL:
        compare(hz, unchanged, checks, rows)
    targets = [row for row in rows if 'pelvis_pass' in row]
    require(len(targets) == 4, 'missing acceptance windows')
    for name, data in (('Checks', checks), ('Comparison', rows)):
        path = RESULTS / (('Unchanged' if unchanged else '') + name + '.csv')
        with path.open('w', encoding='utf-8', newline='') as stream:
            writer = csv.DictWriter(stream, fieldnames=dict.fromkeys(k for row in data for k in row))
            writer.writeheader()
            writer.writerows(data)
    return int(any('failure' in check for check in checks)
               or any(not row['pelvis_pass'] or not row['knee_pass'] for row in targets))


if __name__ == '__main__':
    raise SystemExit(main())
