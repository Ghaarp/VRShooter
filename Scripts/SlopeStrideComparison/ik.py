"""Validate and render the UE slope IK experiment. Only Python's standard library is needed."""
import csv
import json
import math
import sys
from itertools import groupby, product
from pathlib import Path

import report as stride
from report import require

HERE = Path(__file__).resolve().parent
OUT = stride.OUT.with_name('SlopeIKComparison')
CASES = list(product(('VR', 'Flat'), (150, 300), stride.ANGLES))
FEET, BODY, SPLIT = 1, 2, 4
INPUT = 'cmps scale phase x load lift pre hz pitch grade floorz factor stride rate run contact ax ay az'.split()
SHARED = 'feetalpha bodyalpha cutoff split suspended warmup bodyrequest body viewrequest viewsupport'.split()
RATES = {'VR': (15, 20), 'Flat': (10, 15)}


def label(case):
    return stride.name(*case, 'A')[:-2]


def check_result(folder, test):
    tests = json.loads((folder / 'index.json').read_text(encoding='utf-8-sig'))['tests']
    item, = [t for t in tests if t['fullTestPath'] == 'VRShooter.Movement.BodyMesh.' + test]
    require(item['state'] == 'Success' and not item['errors'], f'{test} did not pass')
    return item


def check_pass(rows, hz, case, mask):
    frames = stride.validate(rows, hz, *case, 'A', allow_misses=True)
    foot_rate, body_rate = RATES[case[0]]
    foot_alpha = 1 if mask & FEET else foot_rate / hz
    body_alpha = 1 if mask & BODY else body_rate / hz
    for i, (a, b) in enumerate(frames):
        require(all(a[k] == b[k] for k in SHARED), f'conflicting IK observations at {i}')
        require(all(a[k] in (0, 1) for k in ('split', 'suspended', 'warmup')), f'flags at {i}')
        require(a['warmup'] == rows[0]['warmup'] and a['cutoff'] == rows[0]['cutoff'] > 0, f'profile at {i}')
        require(abs(a['feetalpha'] - foot_alpha) < 1e-6 and abs(a['bodyalpha'] - body_alpha) < 1e-6,
                f'filter weights at {i}')
        # Trust the unrounded engine comparison only inside the CSV rounding interval.
        if a['hit'] and b['hit']:
            margin = abs(a['bottom'] - b['bottom']) - a['cutoff']
            require(abs(margin) < 2e-9 or (margin > 0) == a['split'], f'split at {i}')
        else:
            require(not a['split'], f'split without two hits at {i}')
        require(a['suspended'] == bool(a['split'] and not (mask & SPLIT)), f'suspension at {i}')
        for k, target in (('body', 'bodyrequest'), ('viewsupport', 'viewrequest')):
            if i or mask & BODY:
                old = frames[i-1][0][k] if i else 0
                expected = old + (a[target] - old) * a['bodyalpha']
                require(abs(a[k] - expected) < .0001, f'{k} filter at {i}')
        for side, r in enumerate((a, b)):
            require(r['contact'] in (0, 1) and (abs(r['lift'] - r['scale']) <= 1e-6 or
                    r['contact'] == (r['lift'] <= r['scale'])), f'animation at {i}')
            expected_support = bool(r['contact'] and r['hit'] and not r['suspended'])
            require(r['planted'] == expected_support, f'support at {i}')
            if expected_support:
                require(abs(r['request'] - r['bottom']) < .00001, f'planted target at {i}')
            if mask & FEET:
                require(abs(r['request'] - r['smooth']) < .00001, f'foot bypass at {i}')
            elif i:
                old = frames[i-1][side]
                free = a['body'] + r['lift']
                if r['hit'] and not r['suspended']:
                    z = old['limit'] + (r['request'] - old['limit']) * r['feetalpha']
                    if not r['planted']:
                        z = max(z, free)
                else:
                    z = free + (old['limit'] - old['body'] - old['lift']) * (1 - r['feetalpha'])
                require(abs(z - r['smooth']) < .0001, f'foot filter at {i}')
            require(r['reach'] <= .01, f'99% reach exceeded at {i}')
    return rows


def compare_inputs(rows, ref, fields):
    require(len(rows) == len(ref), 'different frame counts')
    for i, (r, original) in enumerate(zip(rows, ref)):
        for k in fields:
            require(abs(r[k] - original[k]) <= 1e-5, f'{k} differs at frame {i//2}, leg {i%2}')


def stance(leg):
    """Use animation alone. Anchor is the landing frame, even when the solve loses the target."""
    n = len(leg)
    anchor = [None] * n
    state = ['swing'] * n
    events = dict(land=[], rise=[], off=[], loss=[])
    start = None
    for i, r in enumerate(leg):
        if r['contact']:
            if i and not leg[i-1]['contact']:
                start = i
                events['land'].append(i)
            if not r['planted'] and (not i or not leg[i-1]['contact'] or leg[i-1]['planted']):
                events['loss'].append(i)
            anchor[i] = start
            state[i] = 'partial'
        elif i and leg[i-1]['contact']:
            events['off'].append(i)
            if start is not None:
                rise = i
                while rise > start + 1 and leg[rise-1]['lift'] > leg[rise-2]['lift']:
                    rise -= 1
                state[start:rise] = ['hold'] * (rise - start)
                state[rise:i] = ['rise'] * (i - rise)
                events['rise'].append(rise)
                start = None
    return state, anchor, events


def maximum(values):
    valid = (i for i, v in enumerate(values) if v is not None)
    i = max(valid, key=values.__getitem__, default=None)
    return (values[i], i) if i is not None else (None, None)


def changes(values):
    return [None] + [abs(y - x) for x, y in zip(values, values[1:])]


def packed(values):
    return [round(v, 4) if v is not None else None for v in values]


def measure_leg(leg, hz):
    state, anchor, events = stance(leg)
    require(min(len(events[k]) for k in ('land', 'rise', 'off')) >= 2, 'missing animation cycles')
    early = [i for i, s in enumerate(state) if s == 'hold']
    complete = [i for i, s in enumerate(state) if s in ('hold', 'rise')]
    swing = [i for i, s in enumerate(state) if s == 'swing']
    peaks = {}
    def record(key, values, subset=None):
        if subset is not None:
            ix = max(subset, key=values.__getitem__, default=None)
            val = values[ix] if ix is not None else None
        else:
            val, ix = maximum(values)
        peaks[key] = val
        peaks[key + 'Frame'] = ix

    data = dict(state=state, anchor=anchor, events=events)
    for prefix, bone in (('pre', 'a'), ('', 'ball')):
        x, y, z = [bone + axis for axis in 'xyz']
        gap = [r[z] - r['floorz'] - (r[x] - r['x']) * math.tan(math.radians(r['pitch'])) for r in leg]
        drift = [math.hypot(r[x] - leg[j][x], r[y] - leg[j][y]) if j is not None else None
                 for r, j in zip(leg, anchor)]
        record(prefix + 'gap', [max(0., v) for v in gap], early)
        record(prefix + 'depth', [max(0., -v) for v in gap], swing)
        record(prefix + 'sink', [max(0., -v) for v in gap], early)
        record(prefix + 'drift', drift, early)
        record(prefix + 'total', drift, complete)
        data[prefix + 'gap'] = packed(gap)
        data[prefix + 'drift'] = packed(drift)
    for key in ('pre', 'post'):
        record(key, changes([r[key] for r in leg]))
        peaks[key + 'Dps'] = peaks[key] * hz
    record('lag', [abs(r['smooth'] - r['request']) for r in leg])
    record('final', [abs(r['ballz'] - r['limit']) for r in leg])
    record('reach', [r['reach'] for r in leg])
    peaks.update(loss=sum(int(r['contact'] and not r['planted']) for r in leg),
                 misses=sum(int(not r['hit']) for r in leg), stances=len(events['rise']))
    # Preserve the source precision for events. Adjacent lifts can differ by less than 0.0001 cm.
    for k in ('pre', 'post', 'reach', 'load', 'lift'):
        data[k] = [r[k] for r in leg]
    for k in ('planted', 'hit'):
        data[k] = [int(r[k]) for r in leg]
    for k in ('hipx','hipz','kneex','kneez','footx','footz','ballx','ballz','ax','az','request','smooth','limit','bottom'):
        data[k] = packed(r[k] - r['x' if k.endswith('x') else 'floorz'] if k != 'bottom' or r['hit'] else None for r in leg)
    data['stats'] = peaks
    return data

def measure(rows, hz, case):
    left = rows[::2]
    stats = dict(suspended=sum(int(r['suspended']) for r in left), split=sum(int(r['split']) for r in left),
                 warmup=int(left[0]['warmup']), cutoff=left[0]['cutoff'], feetalpha=left[0]['feetalpha'],
                 bodyalpha=left[0]['bodyalpha'], stride=left[0]['stride'], factor=left[0]['factor'])
    stats['pelvis'], stats['pelvisFrame'] = maximum(changes([r['pelz']-r['floorz'] for r in left]))
    if case[0] == 'VR':
        stats['eye'], stats['eyeFrame'] = maximum([r['eyeerror'] for r in left])
        stats['view'], stats['viewFrame'] = maximum(changes([r['viewz']-r['floorz'] for r in left]))
    else:
        stats.update(eye=None, eyeFrame=None, view=None, viewFrame=None)
    data = dict(stats=stats, legs=[measure_leg(rows[s::2], hz) for s in (0, 1)])
    data['breaks'] = [i for i, r in enumerate(left) if r['suspended'] and (not i or not left[i-1]['suspended'])]
    for k in ('suspended', 'split'):
        data[k] = [int(r[k]) for r in left]
    for k in ('phase', 'x', 'floorz'):
        data[k] = packed(r[k] for r in left)
    for k in ('pelx', 'pelz', 'bodyrequest', 'body', 'viewrequest', 'viewsupport'):
        data[k] = packed(r[k] - r['x' if k == 'pelx' else 'floorz'] for r in left)
    return data


def references(hz):
    check_result(stride.OUT / f'Stream{hz}', 'SlopeStrideComparison')
    controls = {}
    with (stride.OUT / f'Stream{hz}.csv').open(encoding='utf-8-sig', newline='') as stream:
        for name, group in groupby(csv.DictReader(stream), lambda row: row['trial']):
            if name.endswith('_A'):
                require(name[:-2] not in controls, 'duplicate reference')
                controls[name[:-2]] = stride.samples(group)
    return controls


def evaluate(group, case, hz, reference):
    """Keep raw rows only for the eight neighboring trials of a single condition."""
    results, valid = {}, {}
    for name, batch in groupby(group, lambda row: row['trial']):
        suffix = name.rsplit('_', 1)[1]
        require(len(suffix) == 1 and suffix in '01234567', 'unexpected switch setting')
        mask = int(suffix)
        try:
            require(mask not in results, 'duplicate trial')
            rows = check_pass(stride.samples(batch), hz, case, mask)
            if not mask:
                require(reference, 'missing curve A reference')
                stride.validate(reference, hz, *case, 'A')
                compare_inputs(rows, reference, reference[0].keys())
            else:
                require(0 in valid, 'missing or invalid saved mode')
                compare_inputs(rows, valid[0], INPUT)
                require(rows[0]['cutoff'] == valid[0][0]['cutoff'], 'changed original cutoff')
            results[mask] = measure(rows, hz, case)
            valid[mask] = rows
        except (ValueError, KeyError, TypeError) as err:
            valid.pop(mask, None)
            results[mask] = dict(error=str(err))
    for mask in range(8):
        results.setdefault(mask, dict(error='missing trial'))
        if 0 not in valid and mask in valid:
            results[mask] = dict(error='invalid saved mode')
        elif mask & SPLIT and mask in valid:
            active = valid.get(mask - SPLIT)
            if not active:
                results[mask] = dict(error='missing or invalid guard control')
            elif not any(r['split'] or r['warmup'] for r in active):
                try:
                    compare_inputs(valid[mask], active, active[0].keys())
                except ValueError as err:
                    results[mask] = dict(error=f'inactive guard changed pose ({err})')
    return results


def batches(prefix, hz, root=OUT):
    cases = {label(case): case for case in CASES}
    errors, ready = {}, {}
    try:
        check_result(root / f'{prefix}{hz}', 'SlopeIKComparison')
        controls = references(hz)
        with (root / f'{prefix}{hz}.csv').open(encoding='utf-8-sig', newline='') as stream:
            for name, group in groupby(csv.DictReader(stream), lambda row: row['trial'].rsplit('_', 1)[0]):
                require(name in cases, 'unknown condition')
                require(name not in ready, f'duplicate condition {name}')
                case = cases[name]
                trials = evaluate(group, case, hz, controls.get(name))
                ready[name] = trials
    except (OSError, KeyError, ValueError, TypeError, csv.Error, AttributeError) as err:
        ready.clear()
        errors['capture'] = str(err)
    for name in cases:
        if name not in ready:
            ready[name] = {m: dict(error=errors.get('capture', 'missing condition')) for m in range(8)}
        for m, trial in ready[name].items():
            if 'error' in trial:
                errors[f'{name}_{m}'] = trial['error']
    return ready, errors


def table(case, hz, trials):
    for mask, trial in sorted(trials.items()):
        if 'error' in trial:
            continue
        for side, leg in enumerate(trial['legs']):
            row = dict(player=case[0], speed=case[1], grade=case[2], hz=hz, mask=mask, leg='LR'[side],
                       feet=int(not mask & FEET), pelvisFilter=int(not mask & BODY), guard=int(not mask & SPLIT),
                       **trial['stats'], **leg['stats'])
            control = trials[0]['legs'][side]['stats'] | trials[0]['stats']
            for key in ('depth', 'gap', 'sink', 'drift', 'total', 'loss', 'suspended', 'post', 'postDps',
                        'pelvis', 'eye', 'view', 'lag', 'final'):
                row['delta_' + key] = row[key] - control[key] if row[key] is not None else None
            yield row


def export(prefix):
    template = (HERE / 'ik.template').read_text(encoding='utf-8')
    top, end = template.split('__TRIALS__')
    rows, issues = [], {}
    with (OUT / 'compare.tmp').open('w', encoding='utf-8') as html:
        html.write(top)
        for hz in stride.RATES:
            ready, errors = batches(prefix, hz)
            issues.update({f'{hz}/{k}': v for k, v in errors.items()})
            active = 0
            for case in CASES:
                trials = ready.pop(label(case))
                rows.extend(table(case, hz, trials))
                active += sum(t['stats']['split'] for mask, t in trials.items() if mask & SPLIT and 'stats' in t)
                key = '/'.join(map(str, (*case, hz)))
                payload = json.dumps(trials, allow_nan=False, separators=(',', ':')).replace('<', r'\u003c')
                html.write(f'<script type="application/json" id="{key}">{payload}</script>\n')
            if not active:
                issues[f'{hz}/positive control'] = 'No guard bypass was exercised'
        html.write(end)
    (OUT / 'issues.json').write_text(json.dumps(issues, indent=2), encoding='utf-8')
    with (OUT / 'measures.csv').open('w', encoding='utf-8-sig', newline='') as stream:
        if rows:
            writer = csv.DictWriter(stream, fieldnames=rows[0])
            writer.writeheader()
            writer.writerows(rows)
    (OUT / 'compare.tmp').replace(OUT / 'compare.html')
    print(f'{len(rows)//2}/576 passes, {len(issues)} issues', list(issues.items())[:4])
    return int(bool(issues))


if __name__ == '__main__':
    sys.exit(export(sys.argv[1] if len(sys.argv) > 1 else 'Run'))
