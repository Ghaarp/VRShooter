"""Validate UE slope trials and build the local comparison. Uses only the standard library."""
import csv
import json
import math
import sys
from itertools import groupby, product
from pathlib import Path
from statistics import mean

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[1] / 'Out' / 'SlopeStrideComparison'
CURVES = dict(A=[1, .95, .80, .70], B=[1, .90, .80, .70],
              C=[1, .90, .75, .65], D=[1, .95, .75, .65])
ANGLES = [0, 15, -15, 25, -25, 30, -30, 35, -35]
RATES = (60, 90)
CONDITIONS = list(product(('VR', 'Flat'), (150, 300), ANGLES, CURVES))
COMMON = 'cmps scale phase x pelx pelz viewz eyeerror hz pitch grade floorz factor stride rate run'.split()


def factor(angle, variant):
    i, r = divmod(abs(angle), 15)
    values = CURVES[variant]
    return values[i] + (values[i + 1] - values[i]) * r / 15


def name(mode, speed, angle, variant):
    return f"{mode}_{174 if mode == 'VR' else 0}_{speed}_{angle}_0_{variant}"


def require(ok, message):
    if not ok:
        raise ValueError(message)


def validate(rows, hz, mode, speed, angle, variant, *, allow_misses=False):
    require(len(rows) == 8 * hz, f'{len(rows)} leg samples, expected {8 * hz}')
    frames = []
    pitch = math.radians(angle)
    tangent = math.tan(pitch)
    origin = 2000 + 12 / math.cos(pitch) if angle else 0
    scale = 174 / 168 if mode == 'VR' else 1
    running = speed == 300
    for i in range(4 * hz):
        pair = rows[2*i:2*i+2]
        for side, row in enumerate(pair):
            require(all(math.isfinite(x) for x in row.values()), f'non-finite sample at {i}')
            require((row['frame'], row['side'], row['hz']) == (i, side, hz), f'wrong index or rate at {i}')
            require(row['hit'] in (0, 1) and (allow_misses or row['hit']) and row['planted'] in (0, 1),
                    f'invalid support at {i}')
            # The authored balance can overshoot slightly. Match the IK clamp for weight display.
            row['load'] = min(1., max(-1., row['load']))
            require(0 <= row['pre'] <= 180 and 0 <= row['post'] <= 180, f'invalid knee at {i}')
        a, b = pair
        require(all(a[k] == b[k] for k in COMMON) and a['load'] == -b['load'], f'inconsistent legs at {i}')
        require(abs(a['scale'] - scale) < .001 and a['run'] == running, f'scale or gait at {i}')
        require(abs(a['cmps'] - speed) < .1, f'speed at {i}')
        require(abs(a['pitch'] - angle) < .02 and abs(a['grade'] - abs(angle)) < .02, f'grade at {i}')
        require(abs(a['floorz'] - origin - a['x'] * tangent) < .01, f'floor at {i}')
        require(abs(a['factor'] - factor(angle, variant)) < .0001, f'factor at {i}')
        require(a['stride'] > 0 and abs(a['stride'] * a['rate'] * scale * (350 if running else 150) - speed) < .1,
                f'stride × rate at {i}')
        require(0 <= a['phase'] <= 1, f'phase range at {i}')
        if i:
            prev = frames[-1][0]
            advance = (a['phase'] - prev['phase']) % 1
            require(0 < advance < .5, f'phase discontinuity at {i}')
            require(abs(a['x'] - prev['x'] - speed / hz) < .01, f'horizontal displacement at {i}')
        frames.append(pair)
    return frames


def peak(values):
    i = max(range(len(values)), key=lambda j: abs(values[j]))
    return abs(values[i]), i


def leg_metrics(leg, hz, angle):
    # First differences end at the selected frame. Second differences are centered on it.
    events = dict(off=[], on=[], transfer=[])
    slip2 = []
    sign = 0
    pitch = math.radians(angle)
    for i, r in enumerate(leg):
        if r['load']:
            next_sign = 1 if r['load'] > 0 else -1
            if sign and sign != next_sign:
                events['transfer'].append(i)
            sign = next_sign
        if not i:
            continue
        p = leg[i-1]
        if p['planted'] != r['planted']:
            events['on' if r['planted'] else 'off'].append(i)
        if min(p['planted'], r['planted'], p['load'], r['load']) > 0:
            along = (r['ballx']-p['ballx'])*math.cos(pitch) + (r['ballz']-p['ballz'])*math.sin(pitch)
            slip2.append((along**2 + (r['bally']-p['bally'])**2) * hz**2)
    require(min(map(len, events.values())) >= 2, 'missing repeated support transitions')
    m = {}
    for key in ('pre', 'post'):
        d = [0.] + [r[key]-p[key] for p, r in zip(leg, leg[1:])]
        dd = [0.] + [d[i+1]-d[i] for i in range(1, len(d)-1)]
        m[key], m[key+'Frame'] = peak(d)
        m[key+'Dps'] = m[key] * hz
        m[key+'Second'], m[key+'SecondFrame'] = peak(dd)
        for event, indices in events.items():
            n = key + event.title()
            m[n+'Frame'] = max(indices, key=lambda j: abs(d[j]))
            m[n] = abs(d[m[n+'Frame']])
    m['slip'] = math.sqrt(mean(slip2)) if slip2 else None
    depth = [max(0., r['floorz'] + (r['ballx']-r['x'])*math.tan(pitch) - r['ballz']) for r in leg]
    m['depth'], m['depthFrame'] = peak(depth)
    m['reach'] = max(0., max(r['reach'] for r in leg))
    return m, events


def measure(frames, hz, mode, angle):
    left = [f[0] for f in frames]
    wraps = [i for i in range(1, len(left)) if left[i]['phase'] < left[i-1]['phase']]
    require(len(wraps) >= 2, 'no complete cycle')
    cycles = len(wraps) + left[-1]['phase'] - left[0]['phase']
    step = cycles / (len(left)-1)
    require(all(abs((r['phase']-p['phase']) % 1 - step) < .0001 for p, r in zip(left, left[1:])),
            'irregular phase progression')
    pelvis = [r['pelz'] - r['floorz'] for r in left]
    m = {k: left[0][k] for k in ('stride', 'rate', 'scale', 'factor', 'cmps', 'pitch')}
    m.update(cadence=120*step*hz, cycles=cycles, eye=max(r['eyeerror'] for r in left) if mode=='VR' else None)
    m['pelvis'], m['pelvisFrame'] = peak([0.] + [b-a for a, b in zip(pelvis, pelvis[1:])])
    legs, events = zip(*(leg_metrics(leg, hz, angle) for leg in zip(*frames)))
    return dict(metrics=m, legs=legs, events=events, wraps=wraps)


def playback(frames):
    # Keep real sample indices. Only display coordinates are rounded and made relative to the moving floor.
    def foot(r):
        xy = [round(r[k] - r['x' if k.endswith('x') else 'floorz'], 3)
              for k in ('hipx','hipz','kneex','kneez','footx','footz','ballx','ballz')]
        return [r['pre'], r['post'], int(r['planted']), *xy]
    return [[a['phase'], a['load'], round(a['pelx']-a['x'], 3), round(a['pelz']-a['floorz'], 3),
             foot(a), foot(b), round(a['x'], 3)]
            for a, b in frames]


def samples(group):
    return [{key: float(value) for key, value in row.items() if key != 'trial'} for row in group]


def read_batch(path, hz):
    expected = {name(*k): k for k in CONDITIONS}
    valid, errors, seen = {}, {}, set()
    if path.exists():
        with path.open(encoding='utf-8-sig', newline='') as stream:
            for label, group in groupby(csv.DictReader(stream), lambda row: row['trial']):
                if label not in expected:
                    errors[str(label)] = 'unknown trial'
                    continue
                key = expected[label]
                mode, speed, angle, variant = key
                try:
                    require(label not in seen, 'duplicate trial')
                    seen.add(label)
                    frames = validate(samples(group), hz, *key)
                    trial = measure(frames, hz, mode, angle)
                    trial['frames'] = playback(frames)
                    trial['strideRange'] = [min(f[0]['stride'] for f in frames), max(f[0]['stride'] for f in frames)]
                    valid[key] = trial
                except (KeyError, ValueError, TypeError) as err:
                    valid.pop(key, None)
                    errors[label] = str(err)
    for label in expected.keys() - seen:
        errors[label] = 'missing trial'
    for key, trial in list(valid.items()):
        mode, speed, angle, variant = key
        level = valid.get((mode, speed, 0, 'A'))
        error = ''
        if not level:
            error = 'level control unavailable'
        elif not angle and trial['frames'] != level['frames']:
            error = 'level poses differ'
        elif any(abs(s - level['metrics']['stride']*factor(angle, variant)) > .0001 for s in trial['strideRange']):
            error = 'incorrect effective stride'
        if error:
            errors[name(*key)] = error
            del valid[key]
    return valid, errors


def checked_batch(prefix, hz):
    # A partial output can survive an Editor failure, including a failed asset or pose assertion.
    report = OUT / f'{prefix}{hz}' / 'index.json'
    try:
        results = json.loads(report.read_text(encoding='utf-8-sig'))['tests']
        test, = [t for t in results if t['fullTestPath'] == 'VRShooter.Movement.BodyMesh.SlopeStrideComparison']
        require(test['state'] == 'Success' and not test['errors'], 'UE slope test did not pass')
        return read_batch(OUT / f'{prefix}{hz}.csv', hz)
    except (OSError, KeyError, ValueError, TypeError, csv.Error) as err:
        return {}, {name(*key): f'invalid {hz} Hz batch ({err})' for key in CONDITIONS}


def collect(prefix):
    table, issues, data = [], {}, {}
    for hz in RATES:
        valid, errors = checked_batch(prefix, hz)
        issues.update({f'{hz}/{label}': error for label, error in errors.items()})
        for mode, speed, angle, variant in CONDITIONS:
            condition = f'{mode}/{speed}/{angle}/{hz}'
            group = data.setdefault(condition, {})
            t = valid.get((mode, speed, angle, variant))
            if t is None:
                group[variant] = {'error': errors[name(mode, speed, angle, variant)]}
                continue
            group[variant] = t
            baseline = valid.get((mode, speed, angle, 'A'))
            for side, leg in enumerate(t['legs']):
                row = dict(player=mode, speed=speed, angle=angle, hz=hz, curve=variant, leg='LR'[side],
                           **t['metrics'], **leg, comparison='A' if baseline else 'unavailable')
                for k in ('cadence', 'pre', 'post', 'postSecond', 'postOff', 'postOn', 'postTransfer',
                          'pelvis', 'slip', 'depth', 'reach', 'eye'):
                    before = baseline and baseline['legs'][side].get(k, baseline['metrics'].get(k))
                    row['delta_' + k] = row[k] - before if row[k] is not None and before is not None else None
                table.append(row)
    return data, table, issues


def export(prefix):
    data, rows, issues = collect(prefix)
    print(f'{len(rows)//2}/{len(CONDITIONS)*len(RATES)} passes, {len(issues)} issues')
    for key, reason in issues.items():
        print(key, reason)
    (OUT / 'issues.json').write_text(json.dumps(issues, indent=2), encoding='utf-8')
    with (OUT / 'measures.csv').open('w', encoding='utf-8-sig', newline='') as stream:
        if rows:
            writer = csv.DictWriter(stream, fieldnames=rows[0])
            writer.writeheader()
            for row in rows:
                writer.writerow({k: round(v, 7) if isinstance(v, float) else v for k, v in row.items()})
    template = (HERE / 'viewer.template').read_text(encoding='utf-8')
    embed = json.dumps(dict(curves=CURVES, trials=data), allow_nan=False, separators=(',', ':'))
    page = template.replace('__CAPTURE__', embed.replace('<', r'\u003c'))
    (OUT / 'compare.html').write_text(page, encoding='utf-8')
    return int(bool(issues))


if __name__ == '__main__':
    sys.exit(export(sys.argv[1] if len(sys.argv) > 1 else 'Stream'))
