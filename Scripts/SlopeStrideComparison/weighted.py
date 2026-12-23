"""Verify three synchronized Unreal recordings and publish the local pelvis comparison."""
import csv
import json
import math
import sys
from itertools import groupby, zip_longest

import anchors as ac
import ik
import report
from anchor_marks import OUT as BASE
from report import require

OUT = BASE.with_name('WeightedPelvis')
EXTRA = 'balance weight strideoffset prevground ground free offset hasrange controlshift appliedtorso aimx aimy aimz'.split()
INPUT = ac.PAIR_INPUT + 'balance strideoffset markland marklift prevphase land rise hold anchored anchorx anchory anchorz landphase landx landy landz'.split()
TARGET = 'applied planted smooth targetx targety targetz aimx aimy aimz'.split()
ERRORS = (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, csv.Error)


def recordings(folder, prefix, hz):
    path = folder / f'{prefix}{hz}'
    ik.check_result(path, 'WeightedPelvis')
    log = path.with_suffix('.log').read_text(encoding='utf-8', errors='replace')
    require('TEST COMPLETE. EXIT CODE: 0' in log, 'unsuccessful capture')
    with path.with_suffix('.csv').open(encoding='utf-8-sig', newline='') as stream:
        reader = csv.DictReader(stream)
        require(reader.fieldnames and len(set(reader.fieldnames)) == len(reader.fieldnames)
                and reader.fieldnames[-len(EXTRA):] == EXTRA, 'invalid columns')
        for name, group in groupby(reader, lambda r:r['trial'][:-2]):
            trials = {}
            for trial, batch in groupby(group, lambda r:r['trial']):
                require(trial in (name+'_0', name+'_1', name+'_2') and trial not in trials, f'unexpected mode {trial}')
                trials[trial] = report.samples(batch)
            yield name, trials


def same(rows, ref, fields, label):
    require(len(rows) == len(ref), f'{label} incomplete')
    for j, (r, other) in enumerate(zip(rows, ref)):
        for k in fields:
            require(r[k] == other[k], f'{label} {k} at frame {j//2}, leg {j%2}')


def validate(triple, controls, hz, case, marks):
    a, b, c = triple
    for mode, rows in enumerate((a,b)):
        original = controls[mode]
        same(rows, original, original[0].keys(), 'AB'[mode])
    # report.validate clamps the old signed load in place. Compare raw samples first.
    for rows in (b,c):
        same(rows, a, INPUT, 'input')
    same(c, b, TARGET, 'request')
    ac.validate_pair(a, b, hz, case, controls[0], marks)
    frames = report.validate(c, hz, *case, 'A', allow_misses=True)
    for side in (0,1):
        ac.check_leg(c[side::2], marks[1+2*side:3+2*side])
        ac.check_motion(c[side::2])
    for i, pair in enumerate(frames):
        l,r = pair
        require(all(l[k] == r[k] for k in ik.SHARED + ['balance','controlshift','appliedtorso','shift','eyedelta']),
                f'contradictory pose {i}')
        require(l['suspended'] == bool(l['split'] and not l['continuous']) and l['applied'] == l['continuous'],
                f'plane guard {i}')
        for side, row in enumerate(pair):
            require(abs(row['load'] - (-1 if not side else 1)*max(-1,min(1,row['balance']))) < 1e-6,
                    f'signed balance {i}')
            if row['applied']:
                require(row['hit'] and row['planted']==row['anchored'], f'stance {i}')
                require(all(abs(row['aim'+k]-row['target'+k]-row['d'+k])<1e-5 for k in 'xyz'), f'control {i}')
    return triple


def side_solution(r, previous):
    ground = r['bottom'] - r['plane']
    seed = r['prevground'] if previous is None else previous['ground'] if previous['applied'] else ground
    filtered = seed + (ground-seed)*r['bodyalpha']
    free = filtered + r['plane'] - r['base'] + r['strideoffset']
    target = {**r, **{'anchor'+k:r['target'+k]+r['d'+k] for k in 'xyz'}}
    span = ac.reach_range(target)
    offset = min(span[1], max(span[0], free)) if span else free
    weight = (1 + (1 if r['side'] else -1)*max(-1,min(1,r['balance'])))/2
    checks = dict(weight=weight, prevground=seed, ground=filtered, free=free, offset=offset, hasrange=int(span is not None))
    issues = [key for key,expected in checks.items() if abs(r[key]-expected) > (1e-8 if key=='weight' else 1e-5)]
    if not span:
        issues.append('span')
    return weight*offset, issues


def check_pose(rows, i, mode, vr):
    left,right = pair = rows[2*i:2*i+2]
    issues = [[],[]]
    actual = left['pelz'] - left['inputpelvis']
    if mode == 2 and left['applied']:
        predicted = 0.
        for side, r in enumerate(pair):
            value, issues[side] = side_solution(r, rows[2*i+side-2] if i else None)
            predicted += value
        if abs(predicted - left['shift']) > 1e-5 or abs(predicted-left['controlshift']) > 1e-5:
            issues[0].append('blend')
        if abs(predicted-actual) > .02:
            issues[0].append('pelvis')
        if abs(left['viewsupport']-left['plane']) > 1e-5:
            issues[0].append('view_support')
    if vr:
        residual = left['eyedelta'] - (actual-left['controlshift'])
        if abs(left['appliedtorso']-residual) > .02:
            issues[0].append('torso')
    return issues


def reversals(rows):
    sign = 0
    events = []
    for i,r in enumerate(rows):
        if r['balance']:
            now = 1 if r['balance'] > 0 else -1
            if sign and now != sign:
                events.append(i)
            sign = now
    return events


def stances(leg, touches, hits, hz):
    """Intervals are half open. A clipped first or last step cannot prove a missed stance."""
    for held, items in groupby(range(len(leg)), lambda i:bool(leg[i]['hold'])):
        if not held:
            continue
        indices = list(items)
        start, end = indices[0], indices[-1]+1
        complete = bool(leg[start]['land'] and end < len(leg) and leg[end]['rise'])
        times = [i for i in indices if touches[i]]
        points = [i for i in indices if hits[i]]
        yield dict(start=start, end=end, complete=int(complete), frames=len(indices),
                   firstTouch=times[0] if times else None, firstHit=points[0] if points else None,
                   missingMs=(len(indices)-len(times))*1000/hz, missedPointMs=(len(indices)-len(points))*1000/hz)


def transfer_peaks(stats, key, values, events, hz):
    for name, frames in events.items():
        valid = [i for i in frames if i and values[i] is not None]
        i = max(valid, key=values.__getitem__, default=None)
        stats[key+name] = values[i] if i is not None else None
        stats[key+name+'Frame'] = i
        stats[key+name+'Rate'] = values[i]*hz if i is not None else None


def measure(rows, case, hz, stock, mode, steps, observations):
    # Reuse the common kinematics only. The previous trial's error policy requires rigid contacts.
    t = ac.measure(rows, case, hz, stock, [], [], 0)
    vr = case[0]=='VR'
    common = rows[::2]
    stats = t['stats']
    issues = [check_pose(rows, i, mode, vr) for i in range(len(common))]
    events = {'Reversal':reversals(common)}
    for name,key in [('Land','land'),('Lift','rise')]:
        events[name] = sorted({i//2 for i,r in enumerate(rows) if r[key]})
    events['Transfer'] = sorted(set().union(*events.values()))
    t['switch'] = events['Reversal']
    relative = [r['pelz']-r['plane'] for r in common]
    actual = [r['pelz']-r['inputpelvis'] for r in common]
    torso = [r['appliedtorso'] for r in common]
    t['real'] = ik.packed(actual)
    t['torso'] = ik.packed(torso)
    t['drop'] = [i for i in range(1,len(relative)) if relative[i]-relative[i-1] < -5]
    stats.update(drops=len(t['drop']), lowest=min(relative), splits=sum(r['split'] for r in common),
                 torsoPeak=max(map(abs,torso)), torsoJump=ik.maximum(ik.changes(torso))[0])
    transfer_peaks(stats,'motion',ik.changes(relative),events,hz)
    if mode==2:
        t['blend'] = ik.packed(r['shift'] if r['applied'] else None for r in common)
        descent = [r['freeshift']-v if r['applied'] else None for r,v in zip(common,actual)]
        t['descent'] = ik.packed(descent)
        stats['descent'],stats['descentFrame'] = ik.maximum(descent)
        stats['blendError'] = max((abs(r['shift']-v) for r,v in zip(common,actual) if r['applied']), default=None)
    for side,l in enumerate(t['legs']):
        leg = rows[side::2]
        context = [*case,hz,'ABC'[mode],'LR'[side]]
        l['weight'] = ik.packed(50*(1+max(-1,min(1,r['balance']))*(1 if side else -1)) for r in leg)
        l['aimx'] = ik.packed(r['aimx']-r['x'] for r in leg)
        l['aimz'] = ik.packed(r['aimz']-r['plane'] for r in leg)
        if mode==2:
            l['offset'] = ik.packed(r['offset'] if r['applied'] else None for r in leg)
            l['free'] = ik.packed(r['free'] if r['applied'] else None for r in leg)
        touch, hit, limited, missed = [], [], [], []
        for i,r in enumerate(leg):
            reasons = issues[i][side]
            gap = r['ballz']-ac.height(r,r['ballx'],r['bally'])
            touch.append(int(abs(gap)<=ac.LIMIT))
            dx=dy=dz=None
            outside=False
            success=False
            if r['anchored']:
                dx,dy,dz = (r['ball'+k]-r['anchor'+k] for k in 'xyz')
                success = math.hypot(dx,dy)<=ac.LIMIT and abs(dz)<=ac.LIMIT
                span = ac.reach_range(r)
                shift = r['hipz']-r['hz0']
                outside = span is None or shift < span[0]-1e-5 or shift > span[1]+1e-5
                if not success and mode==2 and r['applied'] and not outside:
                    reasons.append('reachable_miss')
                if not success and mode==1 and not t['conflict'][i]:
                    reasons.append('anchor')
            hit.append(int(success))
            limited.append(int(outside))
            missing = bool(r['hold'] and not success)
            if missing:
                missed.append(i)
            deficit = None if r['anchored'] else max(0.,(0. if r['contact'] else r['inputlift'])-gap)
            if deficit is not None and deficit > ac.LIMIT:
                reasons.append('clearance')
            if r['reach'] > ac.REACH:
                reasons.append('reach')
            if vr and max(t['socket'][i],t['target'][i]) > ac.EYE:
                reasons.append('eye')
            if r['rotationerror'] > .001:
                reasons.append('shared_rotation' if abs(stock[2*i+side]['rotationerror']-r['rotationerror'])<1e-6 else 'rotation')
            if reasons:
                l['events']['bad'].append(i)
            if reasons or missing or (r['hold'] and not touch[-1]):
                observations.append([*context,i,'+'.join(reasons),int(missing),int(outside),gap,dx,dy,dz,deficit])
        l.update(touch=touch,hitpoint=hit,limited=limited)
        full = []
        for step in stances(leg,touch,hit,hz):
            steps.append([*context,*step.values()])
            if step['complete']:
                full.append(step)
        l['events']['miss'] = missed
        l['events']['absent'] = [s['start'] for s in full if s['firstTouch'] is None]
        l['events']['recover'] = [i for i in range(1,len(leg)) if hit[i] and not hit[i-1] and leg[i-1]['hold']]
        ls=l['stats']
        ls['lostTargets'] = ls.pop('lost')
        ls.update(complete=len(full), noFloor=len(l['events']['absent']), noPoint=sum(s['firstHit'] is None for s in full),
                  missingMs=sum(r['hold'] and not b for r,b in zip(leg,touch))*1000/hz,
                  missedPointMs=len(missed)*1000/hz, limitedMisses=sum(limited[i] for i in missed),
                  maxMissMs=max((s['missingMs'] for s in full),default=None), failures=len(l['events']['bad']))
        transfer_peaks(ls,'knee',ik.changes([r['post'] for r in leg]),events,hz)
    return t


def groups(folder, prefix, hz, annotations):
    cases = {ik.label(c):c for c in ik.CASES}
    require(annotations, 'missing marks')
    old = ac.recordings(BASE, 'Final', hz)
    new = recordings(folder, prefix, hz)
    for pair,triple in zip_longest(old,new):
        require(pair and triple and pair[0]==triple[0], f'control order or coverage near {(pair or triple)[0]}')
        name, trials = triple
        require(name in cases, f'unknown or duplicate condition {name}')
        case = cases.pop(name)
        try:
            rows = [trials[name+'_'+s] for s in '012']
            ref = [pair[1][name+'_'+s] for s in '01']
            validate(rows, ref, hz, case, annotations[name])
            timing, steps, notes = [], [], []
            for side in (0,1):
                timing.extend([*case,hz,'LR'[side],*record] for record in ac.match_events(rows[0][side::2])[2])
            panels = [measure(r, case, hz, rows[0], i, steps, notes) for i,r in enumerate(rows)]
            yield case, dict(panels=panels,timing=[r[4:] for r in timing]), timing, steps, notes
        except ERRORS as exc:
            yield case, dict(error=f'{name}: {exc}'), [], [], []
    require(not cases, f'missing controls {list(cases)}')


def summary(rows, case, hz, panels):
    for side in (0,1):
        values = [p['stats'] | p['legs'][side]['stats'] for p in panels]
        for mode,stats in enumerate(values):
            r = dict(player=case[0],speed=case[1],grade=case[2],hz=hz,mode='ABC'[mode],leg='LR'[side])
            r.update(stats)
            for k,v in stats.items():
                if not k.endswith('Frame'):
                    for key,ref in zip('AB',values[:2]):
                        other=ref.get(k)
                        r[key+'delta_'+k] = None if v is None or other is None else v-other
            rows.append(r)


def write(name, columns, rows):
    with (OUT/name).open('w', encoding='utf-8-sig',newline='') as f:
        writer=csv.writer(f)
        writer.writerow(columns.split())
        writer.writerows(rows)


def export(prefix):
    table,timing,steps,notes,issues = [],[],[],[],{}
    try:
        frozen = ac.frozen(BASE)
    except ERRORS as e:
        issues['marks']=str(e)
        frozen={}
    template = (ik.HERE / 'anchor.template').read_text(encoding='utf-8')
    top,end = template.replace('<body>', '<body data-weighted>').split('__TRIALS__')
    with (OUT/'compare.tmp').open('w',encoding='utf-8') as html:
        html.write(top)
        for hz in report.RATES:
            # Commit a rate only after checking control order and coverage to EOF.
            payloads, summaries, events, intervals, flags = {}, [], [], [], []
            try:
                for case,group,ev,st,obs in groups(OUT,prefix,hz,frozen):
                    if 'error' not in group:
                        summary(summaries,case,hz,group['panels'])
                        events.extend(ev)
                        intervals.extend(st)
                        flags.extend(obs)
                    payloads[case]=json.dumps(group,separators=(',',':'),allow_nan=False)
                table.extend(summaries)
                timing.extend(events)
                steps.extend(intervals)
                notes.extend(flags)
            except ERRORS as e:
                payloads = {c:json.dumps(dict(error=str(e))) for c in ik.CASES}
            for case,payload in payloads.items():
                key = '/'.join(map(str,(*case,hz)))
                if '"error":' in payload:
                    issues[key] = json.loads(payload)['error']
                payload = payload.replace('<',r'\u003c')
                html.write(f'<script type="application/json" id="{key}">{payload}</script>\n')
        html.write(end)
    columns = list(dict.fromkeys(k for row in table for k in row))
    write('measures.csv',' '.join(columns),([r.get(k) for k in columns] for r in table))
    write('events.csv','player speed grade hz leg event observed marked offset placementCm status',timing)
    write('stances.csv','player speed grade hz mode leg start end complete frames firstTouch firstHit missingMs missedPointMs',steps)
    write('observations.csv','player speed grade hz mode leg frame issue miss outside gap dx dy dz deficit',notes)
    (OUT/'issues.json').write_text(json.dumps(issues,indent=2),encoding='utf-8')
    (OUT/'compare.tmp').replace(OUT/'compare.html')
    print(f'{len(table)//6}/72 triples, {len(issues)} invalid, {len(notes)} observations')
    if issues:
        print(list(issues.items())[:5])
    return int(bool(issues))


if __name__ == '__main__':
    sys.exit(export(sys.argv[1] if len(sys.argv)>1 else 'Capture'))
