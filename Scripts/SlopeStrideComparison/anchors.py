"""Validate and compare the two recorded Unreal solves, without retiming either one."""
import csv
import json
import math
import sys
from itertools import groupby
from statistics import mean

import ik
import report
from anchor_marks import OUT, extract
from report import require

PAIR_INPUT = ik.INPUT + ('sync inputlift cx cy cz dx dy dz hx hy hz0 upper lower base inputpelvis normalx normaly normalz '
                         'plane continuous y hit bottom split cutoff feetalpha bodyalpha').split()
FLAGS = 'continuous contact split suspended warmup land rise hold anchored applied primary'.split()
LIMIT, REACH, EYE = .1, .01, .02


def height(r, x, y):
    return r['plane'] - ((x-r['x'])*r['normalx'] + (y-r['y'])*r['normaly']) / r['normalz']


def crossed(a, b, mark):
    return a < mark <= b if a <= b else a < mark or mark <= b


def check_geometry(r, frame):
    # The rig may move the pelvis after the leg target was limited. Check the final bones independently.
    hip, knee, ankle = ([r[k+c] for c in 'xyz'] for k in ('hip','knee','foot'))
    upper, lower, span = math.dist(hip,knee), math.dist(knee,ankle), math.dist(hip,ankle)
    require(min(upper, lower, r['upper'], r['lower']) > 0, f'leg length {frame}')
    require(abs(upper+lower-r['upper']-r['lower']) < .001, f'chain length {frame}')
    require(abs(span-.99*(upper+lower)-r['reach']) < 1e-5, f'reach observation {frame}')
    cosine = (span**2-upper**2-lower**2)/(2*upper*lower)
    bend = math.degrees(math.acos(max(-1., min(1., cosine))))
    require(abs(bend-r['post']) < 1e-4, f'knee observation {frame}')
    require(math.hypot(r['hipx']-r['hx'],r['hipy']-r['hy']) < 1e-4 and
            abs(r['hipz']-r['hz0']-r['pelz']+r['inputpelvis']) < 1e-4, f'final hip frame {frame}')
    require(abs(math.degrees(math.atan2(-r['normalx'],r['normalz']))-r['pitch']) < 1e-4 and
            abs(r['normaly']) < 1e-4, f'surface normal {frame}')


def check_leg(leg, marks):
    active = None
    for i, r in enumerate(leg):
        a, b = r['prevphase'], r['sync']
        require(0 <= a <= 1 and 0 <= b <= 1 and 0 < (b-a) % 1 < .5, f'phase history {i}')
        require(not i or a == leg[i-1]['sync'], f'stale phase {i}')
        require(abs(r['phase']-b) <= 1e-6 and abs(r['inputlift']-r['lift']) <= 1e-6, f'input timing {i}')
        require(all(r[k] in (0, 1) for k in FLAGS), f'flags {i}')
        require(abs(r['normalz']) > .5 and abs(r['plane']-r['floorz']) < .001, f'plane {i}')
        require(abs(r['cz']-r['base']-r['inputlift']) < 1e-6, f'centered lift {i}')
        check_geometry(r, i)
        for k, event, mark in zip(('markland', 'marklift'), ('land', 'rise'), marks):
            require(abs(r[k]-mark) < 1e-12 and r[event] == crossed(a, b, mark), f'{event} mark {i}')
        require(r['hold'] == ((b-marks[0]) % 1 < (marks[1]-marks[0]) % 1), f'stance {i}')
        if r['land'] or (not i and r['hold']):
            x, y, z = (r['land'+k] for k in 'xyz')
            if r['land']:
                require(r['anchored'] == r['continuous'], f'unverified landing {i}')
                require(r['landphase'] == b and (x, y, z) == (r['cx'], r['cy'], r['cz']), f'landing {i}')
            else:
                require(0 <= r['landphase'] <= 1 and (b-r['landphase']) % 1 <= (b-marks[0]) % 1, 'warm-up reference')
            active = (x, y, height(r, x, y)) if r['anchored'] else None
        if r['rise']:
            active = None
        require(r['anchored'] == (active is not None), f'anchor lifetime {i}')
        if active:
            require(math.dist(active, [r['anchor'+k] for k in 'xyz']) < .002, f'anchor moved {i}')


def check_motion(leg):
    # Check the swing recurrence once a landing in the recorded window seeds it.
    correction = None
    for i, r in enumerate(leg):
        if not r['applied']:
            correction = None
        elif r['anchored']:
            correction = r['anchorx']-r['cx'], r['anchory']-r['cy'], -max(0.,r['inputlift'])
        elif correction is not None:
            correction = [v*(1-r['feetalpha']) for v in correction]
            duration = (r['markland']-r['marklift']) % 1
            u = min(1., (r['markland']-r['sync']) % 1 / duration)
            x, y = [r['c'+k] + v*u*u*(3-2*u) for k,v in zip('xy', correction)]
            gap = max(0., r['inputlift'] + (correction[2] if r['contact'] else 0))
            aim = [r['target'+k]+r['d'+k] for k in 'xyz']
            require(math.dist(aim, [x, y, height(r,x,y)+gap]) < 1e-4, f'release correction {i}')


def reach_range(r):
    # Reconstruct the unshifted hip and the ankle required to hit the original ball.
    dx = r['anchorx'] - r['dx'] - r['hx']
    dy = r['anchory'] - r['dy'] - r['hy']
    dz = r['anchorz'] - r['dz'] - r['hz0']
    planar = dx*dx + dy*dy
    lo = max(0., (r['upper']-r['lower'])**2 - planar)
    hi = (.99*(r['upper']+r['lower']))**2 - planar
    if hi < lo:
        return None
    return dz + math.sqrt(lo), dz + math.sqrt(hi)


def ranges(pair):
    active = [r for r in pair if r['anchored']]
    spans = [reach_range(r) for r in active]
    conflict = any(s is None for s in spans)
    if spans and not conflict:
        low, high = max(s[0] for s in spans), min(s[1] for s in spans)
        conflict = low > high + 1e-7
        if not conflict:
            return False, (low, high)
    if conflict:
        priority = 0 if pair[0]['primary'] else 1
        for side in (priority, 1-priority):
            if pair[side]['anchored'] and (span := reach_range(pair[side])):
                return True, span
    return conflict, None


def validate_pair(control, candidate, hz, case, ref, marks):
    require(ref, 'missing mask-zero reference')
    ik.compare_inputs(control, ref, ref[0].keys())
    ik.compare_inputs(candidate, control, PAIR_INPUT)
    ik.check_pass(control, hz, case, 0)
    frames = report.validate(candidate, hz, *case, 'A', allow_misses=True)
    for mode, rows in enumerate((control, candidate)):
        for side in range(2):
            check_leg(rows[side::2], marks[1+2*side:3+2*side])
            if mode:
                check_motion(rows[side::2])
        require(all(abs(r['stride']-marks[0]) <= 1e-4 for r in rows), 'unsampled stride')
        require(all(bool(r['applied']) == bool(mode and r['continuous']) for r in rows), 'unexpected solve')
    for i, (a, b) in enumerate(frames):
        require(all(a[k] == b[k] for k in ik.SHARED + ['continuous', 'applied', 'primary', 'shift', 'freeshift']),
                f'contradictory leg records {i}')
        require(a['suspended'] == bool(a['split'] and not a['continuous']), f'guard {i}')
        if not a['applied']:
            continue
        require(a['hit'] and b['hit'], f'missing hit on continuous surface {i}')
        require(abs(a['viewsupport'] - a['plane']) < 1e-5, f'view includes compensation {i}')
        if i and frames[i-1][0]['applied']:
            p = frames[i-1][0]
            require(abs(a['previousbody'] - p['body'] + p['plane']) < 1e-5, f'body history {i}')
            decay = 1-a['bodyalpha']
            require(abs(a['retained'] - (p['shift']-p['freeshift'])*decay) < 1e-5, f'pelvis recovery {i}')
            if case[0] == 'VR':
                previous = p['shift'] + p['eyedelta'] + p['inputpelvis'] - p['pelz']
                require(abs(a['torso'] - previous*decay) < 1e-4, f'torso recovery {i}')
        target = a['bodyrequest'] - a['plane']
        expected = a['previousbody'] + (target - a['previousbody']) * a['bodyalpha']
        require(abs(a['body'] - a['plane'] - expected) < 1e-5, f'relative filter {i}')
        for r in (a, b):
            require(r['planted'] == r['anchored'], f'phase support {i}')
            if r['anchored']:
                for k in 'xyz':
                    require(abs(r['target'+k] + r['d'+k] - r['anchor'+k]) < 1e-5, f'aim {i}')
    return control, candidate


def match_events(leg):
    # Reconstruct observed events using the full precision incoming lift, independently of support.
    raw = [dict(lift=r['inputlift'], contact=r['contact'], planted=r['planted']) for r in leg]
    stages, _, obs = ik.stance(raw)
    timeline = [leg[0]['sync']]
    for r in leg[1:]:
        timeline.append(timeline[-1] + (r['sync']-r['prevphase']) % 1)
    events = {k: obs[k] for k in ('land', 'rise', 'off')}
    records = []
    for mark, key in [('land', 'place'), ('rise', 'release')]:
        marked = [i for i, r in enumerate(leg) if r[mark]]
        events[key] = marked
        observed = obs[mark]
        if mark == 'land':
            # Leave an entry without a subsequent exit out of whole-step timing.
            observed = [i for i in observed if obs['off'] and i < obs['off'][-1]]
        remaining = marked[:]
        for j in observed:
            k = min(remaining, key=lambda i: abs(timeline[i]-timeline[j]), default=None)
            if k is None or abs(timeline[k]-timeline[j]) >= .5:
                records.append((mark, j, None, None, None, 'missing'))
                continue
            remaining.remove(k)
            distance = math.hypot(leg[k]['cx']-leg[j]['cx'], leg[k]['cy']-leg[j]['cy']) if mark == 'land' else None
            records.append((mark, j, k, k-j, distance, 'matched'))
        for i in remaining:
            partial = (not obs['land'] or not obs['off'] or i >= obs['off'][-1]
                       or (i < obs['land'][0] and stages[0]=='partial'))
            records.append((mark, None, i, None, None, 'partial' if partial else 'extra'))
    return stages, events, records


def eye_errors(r, vr):
    if not vr:
        return None, None
    eye = r['eyex'], r['eyey'], r['viewz']
    socket = r['socketx'], r['sockety'], r['socketz']
    support = r['plane'] if r['applied'] else r['viewsupport']
    target = r['x'], r['y'], support + 174
    return tuple(max(abs(a-b) for a, b in zip(eye, pos)) for pos in (socket, target))


def failures(xy, z, deficit, reach, eye, conflict):
    issues = []
    if not conflict and xy is not None and (xy > LIMIT or abs(z) > LIMIT):
        issues.append('anchor')
    if deficit is not None and deficit > LIMIT:
        issues.append('clearance')
    if reach > REACH:
        issues.append('reach')
    if eye is not None and eye > EYE:
        issues.append('eye')
    return issues


def measure(rows, case, hz, stock, timing, violations, mode):
    frames = list(zip(rows[::2], rows[1::2]))
    common = rows[::2]
    vr = case[0] == 'VR'
    data = {}
    stats = {}
    def record(key, series):
        stats[key], stats[key+'Frame'] = ik.maximum(series)

    for k in ('x', 'floorz', 'phase', 'suspended', 'split', 'applied'):
        data[k] = ik.packed(r[k] for r in common)
    data['pelx'] = ik.packed(r['pelx']-r['x'] for r in common)
    pelvis = [r['pelz']-r['plane'] for r in common]
    span = [ranges(p) for p in frames]
    data['conflict'] = [int(c) for c, _ in span]
    data['primary'] = [int(r['primary']) for r in common]
    data['pelz'] = ik.packed(pelvis)
    data['motion'] = ik.packed(ik.changes(pelvis))
    cost = [a['pelz']-b['pelz'] for a, b in zip(stock[::2], common)]
    data['cost'] = ik.packed(cost)
    unconstrained = [r['shift']+r['eyedelta'] if vr else r['freeshift'] for r in common]
    descent = [free+r['inputpelvis']-r['pelz'] if r['applied'] else None for r, free in zip(common, unconstrained)]
    data['descent'] = ik.packed(descent)
    eyes = [eye_errors(r, vr) for r in common]
    data['socket'] = [e[0] for e in eyes]
    data['target'] = [e[1] for e in eyes]
    errors = [max(e) if vr else None for e in eyes]
    record('eye', errors)
    record('extra', cost)
    record('descent', descent)
    record('motion', ik.changes(pelvis))
    stats.update(motionCmS=stats['motion']*hz, pelvisRange=max(pelvis)-min(pelvis),
                 pelvisMean=mean(pelvis), suspended=sum(data['suspended']), conflicts=sum(data['conflict']),
                 cutoff=common[0]['cutoff'])
    data.update(stats=stats, legs=[])
    for side in (0, 1):
        leg = rows[side::2]
        stages, events, records = match_events(leg)
        context = [*case, hz, 'LR'[side]]
        if mode:
            timing.extend([*context, *r] for r in records)
        events['early'] = [k for kind, j, k, delta, d, state in records if kind == 'rise' and delta and delta < 0]
        events['late'] = [k for kind, j, k, delta, d, state in records if kind == 'land' and delta and delta > 0]
        events['bad'] = []
        l = dict(state=stages, events=events)
        for k in ('post','pre','load','lift','hit','planted','bottom','hold','reach','markland','marklift'):
            l[k] = ik.packed(r[k] for r in leg)
        l['rotationerror'] = [r['rotationerror'] for r in leg]
        for k in ('hip','knee','foot','ball','c'):
            l[k+'x'] = ik.packed(r[k+'x']-r['x'] for r in leg)
            l[k+'z'] = ik.packed(r[k+'z']-r['plane'] for r in leg)
        l['anchor'] = ik.packed(r['anchorx'] if r['anchored'] else None for r in leg)
        l['az'] = ik.packed(r['anchorz']-r['plane'] if r['anchored'] else None for r in leg)
        series = {k:[] for k in ('drift','zerror','gap','deficit','depth','slip','jump','low','high','observed')}
        for i, r in enumerate(leg):
            x, y, z = (r['ball'+k] for k in 'xyz')
            gap = z - height(r, x, y)
            xy = dz = slip = deficit = observed = depth = None
            if r['anchored']:
                xy = math.hypot(x-r['anchorx'], y-r['anchory'])
                dz = z-r['anchorz']
                if not i or not leg[i-1]['anchored']:
                    origin = x, y
                slip = math.hypot(x-origin[0], y-origin[1])
            else:
                deficit = max(0., (0 if r['contact'] else r['inputlift']) - gap)
            if not r['contact']:
                depth = max(0., -gap)
                observed = max(0., r['inputlift'] - gap)
            bounds = reach_range(r) if r['anchored'] else None
            prev = leg[i-1]
            jump = math.dist([x,y,z], [prev['ball'+k] for k in 'xyz']) if i else None
            for key, value in zip(series, (xy, dz, gap, deficit, depth, slip, jump, *(bounds or (None,None)), observed)):
                series[key].append(value)
            if not mode:
                continue
            reasons = failures(xy, dz, deficit, r['reach'], errors[i], span[i][0])
            if r['rotationerror'] > .001:
                # Preserve a common rig discrepancy in both traces as a diagnostic.
                shared = abs(stock[2*i+side]['rotationerror'] - r['rotationerror']) < 1e-6
                reasons.append('shared_rotation' if shared else 'rotation')
            if r['applied']:
                lower, upper = span[i][1] or (-math.inf, math.inf)
                retained = -r['torso'] if vr else r['retained']
                intended = min(upper, max(lower, unconstrained[i] + retained))
                if abs(r['pelz']-r['inputpelvis']-intended) > .001:
                    reasons.append('pelvis')
            if reasons:
                events['bad'].append(i)
                violations.append([*context, i, '+'.join(reasons), xy, dz, deficit, r['reach'], errors[i],
                                   r['rotationerror'], stock[2*i+side]['rotationerror']])
        for key, seq in series.items():
            l[key] = ik.packed(seq)
        knee = ik.changes([r['post'] for r in leg])
        l['knee'] = ik.packed(knee)
        stats = {}
        for k in ('drift','zerror','deficit','depth','slip','jump','observed'):
            record(k, [abs(v) if v is not None else None for v in series[k]])
        record('knee', knee)
        record('bend', [r['post'] for r in leg])
        record('reach', [r['reach'] for r in leg])
        record('rotation', l['rotationerror'])
        for name, key in [('landingJump', 'place'), ('releaseJump', 'release')]:
            record(name, [v if i in events[key] else None for i,v in enumerate(series['jump'])])
        stats.update(kneeDps=stats['knee']*hz, jumpCmS=stats['jump']*hz, meanBend=mean(r['post'] for r in leg),
                     supportBend=mean(r['post'] for r in leg if r['hold']),
                     lost=sum(bool(r['hold'] and not r['planted']) for r in leg), failures=len(events['bad']))
        l['stats'] = stats
        data['legs'].append(l)
    return data


def controls(hz):
    ik.check_result(ik.OUT / f'Run{hz}', 'SlopeIKComparison')
    result = {}
    with (ik.OUT / f'Run{hz}.csv').open(encoding='utf-8-sig', newline='') as stream:
        for name, group in groupby(csv.DictReader(stream), lambda row: row['trial']):
            if name.endswith('_0'):
                require(name[:-2] not in result, 'duplicate stock control')
                result[name[:-2]] = report.samples(group)
    return result


def frozen(folder):
    require('TEST COMPLETE. EXIT CODE: 0' in (folder/'Samples.log').read_text(encoding='utf-8', errors='replace'),
            'unsuccessful annotation capture')
    with (folder / 'marks.csv').open(encoding='ascii') as f:
        rows = list(csv.reader(f))
    require(rows == [list(map(str, r)) for r in extract(folder)], 'independent annotations differ')
    return {row[0]: list(map(float, row[1:])) for row in rows}


def recordings(folder, prefix, hz):
    path = folder / f'{prefix}{hz}'
    ik.check_result(path, 'AnchoredSlopeIK')
    require('TEST COMPLETE. EXIT CODE: 0' in path.with_suffix('.log').read_text(encoding='utf-8', errors='replace'),
            'unsuccessful capture')
    with path.with_suffix('.csv').open(encoding='utf-8-sig', newline='') as stream:
        reader = csv.DictReader(stream)
        require(len(reader.fieldnames) == len(set(reader.fieldnames)), 'duplicate columns')
        for name, group in groupby(reader, lambda r:r['trial'][:-2]):
            trials = {}
            for trial, batch in groupby(group, lambda r:r['trial']):
                require(trial in (name+'_0', name+'_1') and trial not in trials, f'duplicate or unknown mode {trial}')
                trials[trial] = report.samples(batch)
            yield name, trials


def pairs(folder, prefix, hz, annotations):
    cases = {ik.label(c): c for c in ik.CASES}
    out = {}
    errors = (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, csv.Error)
    try:
        require(annotations, 'missing or invalid phase annotations')
        refs = controls(hz)
        for name, trials in recordings(folder, prefix, hz):
            require(name in cases, f'unknown condition {name}')
            if name in out:
                out[name] = dict(error='duplicate pair')
                continue
            try:
                case = cases[name]
                control, candidate = validate_pair(trials[name+'_0'], trials[name+'_1'], hz, case,
                                                   refs.get(name), annotations[name])
                timing, failures = [], []
                panels = [measure(rows, case, hz, control, timing, failures, i)
                          for i, rows in enumerate((control, candidate))]
                out[name] = dict(panels=panels, timing=timing, failures=failures)
            except errors as exc:
                out[name] = dict(error=str(exc))
    except errors as exc:
        return {name:dict(error=str(exc)) for name in cases}
    return {name:out.get(name, dict(error='missing pair')) for name in cases}


def write_csv(name, fields, rows):
    with (OUT/name).open('w', encoding='utf-8-sig', newline='') as stream:
        writer = csv.writer(stream)
        writer.writerow(fields)
        writer.writerows(rows)


def export(prefix):
    table, timing, failures, issues = [], [], [], {}
    try:
        annotations = frozen(OUT)
    except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, csv.Error) as e:
        issues['marks'] = str(e)
        annotations = {}
    template = (ik.HERE / 'anchor.template').read_text(encoding='utf-8')
    top, end = template.split('__TRIALS__')
    columns = []
    with (OUT/'compare.tmp').open('w', encoding='utf-8') as html:
        html.write(top)
        for hz in report.RATES:
            for name, pair in pairs(OUT, prefix, hz, annotations).items():
                player, _, speed, grade, _ = name.split('_')
                key = '/'.join([player,speed,grade,str(hz)])
                if 'error' in pair:
                    issues[key] = pair['error']
                else:
                    timing.extend(pair['timing'])
                    failures.extend(pair.pop('failures'))
                    for side in (0,1):
                        raw = [t['stats'] | t['legs'][side]['stats'] for t in pair['panels']]
                        for mode, stats in enumerate(raw):
                            row = dict(player=player, speed=speed, grade=grade, hz=hz, leg='LR'[side], mode=mode, **stats)
                            for k, v in stats.items():
                                if not k.endswith('Frame'):
                                    row['delta_'+k] = v-raw[0][k] if v is not None and raw[0][k] is not None else None
                            columns = list(row)
                            table.append(list(row.values()))
                    pair['timing'] = [r[4:] for r in pair['timing']]
                payload = json.dumps(pair, separators=(',',':'),allow_nan=False).replace('<',r'\u003c')
                html.write(f'<script type="application/json" id="{key}">{payload}</script>\n')
        html.write(end)
    write_csv('measures.csv', columns, table)
    write_csv('events.csv', 'player speed grade hz leg event observed marked offset placementCm status'.split(), timing)
    write_csv('violations.csv', 'player speed grade hz leg frame issue xy z clearance reach eye rotation stockRotation'.split(), failures)
    (OUT/'issues.json').write_text(json.dumps(issues, indent=2), encoding='utf-8')
    (OUT/'compare.tmp').replace(OUT/'compare.html')
    print(f'{len(table)//4}/72 pairs, {len(issues)} invalid, {len(failures)} flagged leg samples')
    if issues:
        print(list(issues.items())[:5])
    return int(bool(issues))


if __name__ == '__main__':
    sys.exit(export(sys.argv[1] if len(sys.argv)>1 else 'Final'))
