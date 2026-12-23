"""Independent motion and contact checks on measured trial frames."""
import math

import anchors
import full_boxes
import ik
import weighted
from report import require


def surface(layout, x, y):
    """Return walkable top and solid height. A tilted side can occlude the floor."""
    top = solid = None
    for face in layout:
        if 'y' in face and abs(face['y']-y) > face['extent'][1]:
            continue
        a, b = face['x0'], face['x1']
        z, end = face['z0'], face['z1']
        if a <= x <= b:
            h = z + (end-z)*((x-a)/(b-a))
            if solid is None or h > solid:
                top = solid = h
        elif face.get('left', a) <= x <= face.get('right', b) and end != z:
            # At the high edge, the exposed end face is perpendicular to the top.
            h = (z if x < a else end) - (x-(a if x < a else b))*(b-a)/(end-z)
            if solid is None or h > solid:
                top, solid = None, h
    return top, solid


def contact(r, previous, layout):
    floor, solid = surface(layout, r['ballx'], r['bally'])
    gap = r['ballz']-floor if floor is not None else None
    slip = deficit = None
    point = reachable = False
    if r['anchored']:
        slip = math.hypot(r['ballx']-r['anchorx'], r['bally']-r['anchory'])
        point = slip <= anchors.LIMIT and abs(r['ballz']-r['anchorz']) <= anchors.LIMIT
        span = anchors.reach_range(r)
        shift = r['hipz']-r['hz0']
        reachable = span is not None and span[0]-1e-5 <= shift <= span[1]+1e-5
    elif not r['hold'] and solid is not None:
        deficit = max(0., max(0., r['inputlift']) + solid - r['ballz'])
    recovery = bool(previous and previous['anchored'] and not previous['reachable'] and reachable and not r['land'])
    r.update(floor=floor, gap=gap, touch=gap is not None and abs(gap) <= anchors.LIMIT,
             slip=slip, hitpoint=point, reachable=reachable, recovery=recovery, recovered=recovery and point,
             penetration=max(0., solid-r['ballz']) if solid is not None else None, deficit=deficit)


def hill_contacts(leg, events):
    # Match the main contact of each complete cycle. Keep the warm-up and
    # trailing partial cycles in the original dynamic-terrain convention.
    peak = max(leg,key=lambda r:r['reference'])['sync']
    if peak < 0:
        return
    marks = [0]*len(leg)
    for i in events['land']:
        marks[i] = 1
    for i in events['rise']:
        marks[i] = 2
    start = None
    for end in range(1,len(leg)):
        a,b = leg[end-1]['sync'],leg[end]['sync']
        if min(a,b)<0 or not (a<peak<=b if a<=b else a<peak or peak<=b):
            continue
        begin,start = start,end
        if begin is None or leg[begin]['contact'] or leg[end]['contact']:
            continue
        low = min(range(begin,end+1),key=lambda j:(leg[j]['reference'],-j))
        if not leg[low]['contact']:
            continue
        land = low
        while leg[land-1]['contact']:
            land -= 1
        rise = low+1
        while leg[rise]['contact']:
            rise += 1
        if leg[low]['reference']<=0.:
            while rise>low+1 and leg[rise-1]['reference']>0.:
                rise -= 1
        while rise>land+1 and leg[rise-1]['reference']>leg[rise-2]['reference']:
            rise -= 1
        marks[begin+1:end+1] = [0]*(end-begin)
        marks[land],marks[rise] = 1,2
    events['land'] = [i for i,v in enumerate(marks) if v==1]
    events['rise'] = [i for i,v in enumerate(marks) if v==2]


def check_marks(leg, hill=False):
    observed = []
    for i, r in enumerate(leg):
        require(abs(r['reference']-r['scale']) <= 1e-6 or r['contact'] == (r['reference'] <= r['scale']),
                f'wrong contact band at {i}')
        observed.append(dict(lift=r['reference'], contact=r['contact'], planted=True))
    events = ik.stance(observed)[2]
    if hill:
        hill_contacts(leg,events)
    require([i for i,r in enumerate(leg) if i and r['land']] == events['land'], 'landing marks')
    # The first contact may have begun in warm-up, before the first observable landing.
    start = events['land'][0] if events['land'] else len(leg)
    require([i for i,r in enumerate(leg) if i >= start and r['rise']] == events['rise'], 'release marks')
    require(sum(bool(r['rise']) for r in leg[:start]) <= 1, 'repeated warm-up release')


def check_trace(r,layout,i):
    state = r['sweepstate']
    require(state in range(6) and abs(r['sweepnz']) <= 1.000001
            and all(r[k] in range(-1,len(layout)) for k in ('surface','sweepid','edgeid'))
            and (r['edgeid']==-1 or r['surface']==-1), f'invalid trace data at {i}')
    require((state==5 or r['hit']==(state==0))
            and (state==2 or (r['sweepid']==-1)==(state in (1,5))),
            f'invalid ankle sweep at {i}')


def trial_ground(r, previous, layout, i):
    require(r['sweepstate'] in (0,3), f'unsupported ankle sweep at {i}')
    x,y = r['aimx'],r['aimy']
    top,solid = surface(layout,x,y)
    require(solid is not None and abs(solid-r['surfacez']) < .002, f'finite target at {i}')
    if r['edgeid'] >= 0:
        require(r['edgeid'] in range(len(layout)) and r['surface']==-1 and top is None
                and not r['hold'] and not r['anchored'] and previous and previous['applied'],
                f'unsupported swing edge at {i}')
        face,edge = surface([layout[int(r['edgeid'])]],x,y)
        require(face is None and edge is not None and abs(edge-solid) < .002, f'wrong end face at {i}')
        return previous['ground']
    require(r['edgeid']==-1 and r['surface'] in range(len(layout)) and top is not None,
            f'surface ID at {i}')
    same,_ = surface([layout[int(r['surface'])]],x,y)
    require(same is not None and abs(same-top) < .002, f'wrong top at {i}')
    return r['surfacez']


def check_stance(r, previous, box, i, unlocked=False):
    if r['land']:
        require(r['hold'] and all(r['land'+k] == r['c'+k] for k in 'xyz'), f'landing pose at {i}')
    if previous:
        require(r['hold'] == (r['land'] or (previous['hold'] and not r['rise'])), f'stance change at {i}')
    if unlocked:
        # A current support target can disappear on a side hit or while airborne, even within a stance.
        valid = r['hold'] and r.get('grounded',1) and r['sweepstate']==0
        require(r['anchored']==valid, f'current support at {i}')
        if valid:
            require(all(r['anchor'+k] == r['c'+k] for k in 'xy')
                    and abs(r['anchorz']-r['surfacez']) < 1e-5, f'current support position at {i}')
        return
    if previous:
        require(not (previous['anchored'] and r['hold'] and not r['anchored']), f'anchor dropped at {i}')
    if r['anchored']:
        require(r['hold'], f'anchor lifetime at {i}')
        require(all(r['anchor'+k] == r['land'+k] for k in 'xy'), f'anchor XY at {i}')
        if previous and not r['land'] and previous['anchored']:
            require(all(r['anchor'+k] == previous['anchor'+k] for k in 'xyz'), f'anchor drift at {i}')
        elif box and (previous or r['land']):
            require(r['hit'] and abs(r['anchorz']-r['surfacez']) < 1e-5, f'box anchor at {i}')
        elif not box:
            require(not previous or r['land'], f'anchor lifetime at {i}')


def check_leg(r, previous, layout, dynamic, i, unlocked=False):
    require(all(math.isfinite(v) for v in r.values() if isinstance(v, (int, float))), f'nonfinite leg at {i}')
    require(all(r[k] in (0, 1) for k in anchors.FLAGS), f'leg flags at {i}')
    require(abs(r['inputlift']-r['lift']) < 1e-6 and abs(r['cz']-r['base']-r['inputlift']) < 1e-6,
            f'animated lift at {i}')
    anchors.check_geometry(r, i)
    box = r.get('boxmode',0)
    if dynamic or 'boxmode' in r:
        check_trace(r,layout,i)
    if 'boxmode' in r:
        full_boxes.measure(r,layout,dynamic,i,unlocked)
    if dynamic:
        require(r['annotation'] == r['land']+2*r['rise'] and abs(r['inputlift']-r['reference']) < 1e-5,
                f'passive animation at {i}')
    if dynamic or box:
        check_stance(r,previous,box,i,unlocked)
    if r['anchored'] and not box:
        z, _ = surface(layout, r['anchorx'], r['anchory'])
        require(z is not None and abs(z-r['anchorz']) < .002, f'anchor top at {i}')

    r['contribution'] = None
    if not r['applied']:
        return
    require((dynamic or r['hit']) and r['planted'] == r['anchored'], f'support flags at {i}')
    desired = (r['aimx'],r['aimy'],r.get('desiredz',r['aimz']))
    require(all(abs(v-r['target'+k]-r['d'+k]) < 1e-5 for k,v in zip('xyz',desired)), f'control target at {i}')
    if r['anchored']:
        require(all(abs(v-r['anchor'+k]) < 1e-5 for k,v in zip('xyz',desired)), f'stance target at {i}')
    # The original filter stores bottom relative to the center plane. On steps the filter stores world Z.
    sample = dict(r, balance=r['used'])
    if box:
        ground = full_boxes.trial_ground(r,previous,i,unlocked)
        sample.update(plane=0. if dynamic else r['plane'], bottom=ground)
    elif dynamic:
        ground = trial_ground(r, previous, layout, i)
        lift = 0. if r['anchored'] else max(0., r['inputlift'])
        require(abs(r['aimz']-r['surfacez']-lift) < .002, f'local lift at {i}')
        sample.update(plane=0., bottom=ground)
    value, errors = weighted.side_solution(sample, previous)
    require(not set(errors)-{'span'}, f'leg request {errors} at {i}')
    r['contribution'] = value


def check_control(r, previous, direct_xy, filter_z, i, unlocked=False):
    require(r['filterz']==filter_z, f'wrong foot filter at {i}')
    if previous:
        require(abs(r['previousz']-previous['aimz']) < 1e-5, f'foot history at {i}')
    if direct_xy and (unlocked or not r['applied'] or not r['hold']):
        require(all(abs(r['aim'+k]-r['c'+k]) < 1e-5 for k in 'xy'), f'direct XY at {i}')
    target = r['desiredz']
    if filter_z:
        target = r['previousz'] + (target-r['previousz'])*r['feetalpha']
        require(abs(r['request']-r['desiredz']) < 1e-5 and abs(r['smooth']-r['aimz']) < 1e-5,
                f'foot probe at {i}')
    require(abs(r['aimz']-target) < 1e-5, f'foot control Z at {i}')


def check_release(r, previous, smooth, i, direct_xy=False):
    if not smooth or not r['applied'] or r['hold'] or (previous and not previous['applied']):
        require(r.get('releasez',0.) == r.get('releasebase',0.) == 0., f'unexpected release correction at {i}')
    elif previous:
        require(r['releasebase']==previous['pelvisadjust'], f'release reference at {i}')
        if r['rise']:
            if not direct_xy:
                require(all(abs(r['aim'+k]-previous['ball'+k]) < 1e-5 for k in 'xy'), f'release XY at {i}')
            expected = previous['ballz'] - (r['body'] + max(0.,r['inputlift']))
        else:
            expected = r['releasebase'] + (previous['releasez']-previous['releasebase']) * (1.-r['feetalpha'])
        require(abs(r['releasez']-expected) < 1e-5, f'release Z at {i}')


def corrected_shift(f, previous, mixed, i):
    correction = f['pelvisadjust']
    if previous:
        request = 0.
        for r in f['legs']:
            if r['anchored'] and (span := anchors.reach_range(r)):
                load = min(1.,2*r['weight'])
                request += (max(span[0],min(mixed,span[1]))-mixed)*load**2*(3.-2.*load)
        prior = previous['pelvisrequest']
        filtered = min(request, prior+(request-prior)*f['bodyalpha'])
        require(abs(filtered-f['pelvisrequest']) < 1e-5, f'pelvis reach request at {i}')
        old = previous['pelvisadjust']
        require(abs(correction-old-(filtered-old)*f['bodyalpha']) < 1e-5, f'pelvis reach correction at {i}')
    return mixed+correction


def check_body(f, previous, dynamic, vr, i, smooth=False):
    left, right = f['legs']
    shared = ik.SHARED + ['applied', 'reason', 'used', 'controlshift', 'shift', 'eyedelta', 'appliedtorso']
    if dynamic:
        shared.extend(('floorid','grounded'))
    if 'pelvisadjust' in f:
        shared.extend(('pelvisadjust','pelvisrequest'))
        require((smooth and f['applied']) or f['pelvisadjust']==f['pelvisrequest']==0.,
                f'unexpected pelvis correction at {i}')
    require(all(left[k] == right[k] == f[k] for k in shared), f'contradictory leg data at {i}')
    require(f['applied'] == (f['reason'] == 0), f'fallback status at {i}')
    if dynamic:
        require(f['grounded'] in (0,1) and f['reason'] in range(8), f'unknown movement state at {i}')
        require(not f['applied'] or (f['grounded'] and f['floorid'] >= 0 and f['sync'] >= 0),
                f'unsupported pose at {i}')
        require(not f['applied'] or (not f['split'] and abs(left['surfacez']-right['surfacez']) <= f['cutoff']+1e-6),
                f'split guard at {i}')
        if previous:
            travel = 0. if f['grounded'] else f['base']-previous['base']
            old = previous['viewsupport'] + travel
            require(abs(old + (f['plane']-old)*f['bodyalpha']-f['viewsupport']) < .00001, f'view filter at {i}')
    else:
        require(f['continuous'] and abs(f['viewsupport']-f['plane']) < .00001, f'plane view at {i}')

    actual = f['pelz']-f['inputpelvis']
    f.update(shiftError=0., eye=0., torsoError=0.)
    if f['applied']:
        if 'boxmode' in left:
            body = (0. if dynamic else f['plane']) + sum(r['ground']*r['weight'] for r in f['legs'])
            require(abs(body-f['body']) < 1e-5, f'weighted body at {i}')
        shift = left['contribution']+right['contribution']
        if smooth:
            shift = corrected_shift(f,previous,shift,i)
        require(max(abs(f[k]-shift) for k in ('controlshift', 'shift')) < 1e-5, f'weighted shift at {i}')
        f['shiftError'] = abs(actual-shift)
    if vr:
        eye = f['eyex'], f['eyey'], f['viewz']
        socket = f['socketx'], f['sockety'], f['socketz']
        target = f['x'], f['y'], f['viewsupport']+174.
        f['eye'] = max(abs(a-b) for p in (socket, target) for a,b in zip(eye,p))
        f['torsoError'] = abs(f['eyedelta']-(actual-f['controlshift'])-f['appliedtorso'])
    else:
        require(f['appliedtorso'] == 0., f'Flat torso correction at {i}')


def motion(frames, dynamic, hz, stats):
    sign = 0
    for i, f in enumerate(frames):
        old = frames[i-1] if i else f
        now = f['used']
        f['transfer'] = now*sign < 0 or any(r['land'] or r['rise'] for r in f['legs'])
        if now:
            sign = now
        dz = f['pelz'] - old['pelz']
        ground = f['plane'] - old['plane']
        f['groundChange'] = ground
        f['worldChange'] = dz
        f['relativeChange'] = dz-ground
        f['pelvisChange'] = dz if dynamic else dz-ground
        f['drop'] = f['pelvisChange'] < -5
        f['torsoChange'] = f['appliedtorso']-old['appliedtorso']
        f['kneeChange'] = max(abs(a['post']-b['post']) for a,b in zip(f['legs'],old['legs']))
    events = {'Transfer':[i for i,f in enumerate(frames) if f['transfer']]}
    for key in ('pelvis','knee','torso','ground','world','relative'):
        values = [abs(f[key+'Change']) for f in frames]
        weighted.transfer_peaks(stats, key, values, events, hz)
        peak = max(range(1, len(frames)), key=values.__getitem__, default=0)
        stats[key], stats[key+'Frame'], stats[key+'Rate'] = values[peak], peak, values[peak]*hz
    stats['drops'] = sum(f['drop'] for f in frames)
    stats['torsoPeak'] = max(abs(f['appliedtorso']) for f in frames)


def check_blend_stride(frames, filtered):
    # A steady input can give identical output in either mode.
    for i, f in enumerate(frames):
        x = f['blendstride']
        require(math.isfinite(x) and all(r['blendstride']==x for r in f['legs']),
                f'inconsistent Blend Space Stride at {i}')
        if x == -1:
            require(f['phase'] < 0, f'missing active Blend Space at {i}')
            f['blendstride'] = None
            for r in f['legs']:
                r['blendstride'] = None
        elif not filtered:
            require(abs(x-f['stride']) < 1e-5, f'unexpected Stride filtering at {i}')


def check_lead(f, params, lead, i):
    # All replay courses travel along +X. Sort the two physical contacts by
    # progress, independent of the animated lift and the filtered controls.
    points = []
    for r in f['legs']:
        require(r['leadangle']==f['leadangle'] and r['leadoffset']==f['leadoffset'], f'conflicting lead at {i}')
        if not r['hit']:
            continue
        require(r['nz']>0, f'invalid support plane at {i}')
        points.append((r['impactx'],r['impacty'],r['impactz']))
    angle = 0.
    if len(points)==2 and f['cmps']>0.:
        (x,y,z),(u,v,w) = sorted(points)
        if u-x > 1e-8:
            angle = math.degrees(math.atan2(w-z, math.hypot(u-x,v-y)))
    require(abs(angle-f['leadangle'])<1e-5, f'wrong foot angle at {i}')
    offset = float(params['offset']) - (f['leadangle']/params['degrees'] if lead else 0.)
    require(abs(offset-f['leadoffset'])<1e-9, f'wrong clip lead at {i}')


def analyze(frames, layout, params, smooth=False, direct_xy=False, filter_z=False, lead=False, unlocked=False):
    require(frames and layout, 'empty motion or layout')
    dynamic = params['terrain'] != 'slope'
    boxes = params.get('boxes',False)
    mode = frames[0]['legs'][0].get('boxmode')
    require((mode is not None)==boxes, 'box mode missing or unexpected')
    hz, vr = params['hz'], params['mode'] == 'VR'
    for i, face in enumerate(layout):
        require(face['id'] == i and face['x0'] < face['x1'] and
                all(math.isfinite(face[k]) for k in ('x0','x1','z0','z1')), 'invalid finite surface')
        # Hill faces meet along their top edges. Their buried box ends overlap.
        if params['terrain']=='course' and i > params['count']:
            continue
        if i and (i > 1 or params['terrain'] == 'stairs'):
            require(face['left'] >= layout[i-1]['right']-1e-5, 'overlapping terrain')
    for i, f in enumerate(frames):
        old = frames[i-1] if i else None
        for side, r in enumerate(f['legs']):
            require(r.get('boxmode') == mode, f'box mode changed at {i}')
            previous = old['legs'][side] if old else None
            if params.get('finalz'):
                check_control(r,previous,direct_xy,filter_z,i,unlocked)
            check_release(r,previous,smooth,i,direct_xy)
            check_leg(r, previous, layout, dynamic, i, unlocked)
            contact(r, previous, layout)
        if params.get('lead'):
            check_lead(f,params,lead,i)
        check_body(f, old, dynamic, vr, i, smooth)
    legs = [[f['legs'][s] for f in frames] for s in (0,1)]
    rows = legs[0]+legs[1]
    held = [r for r in rows if r['hold']]
    complete = []
    for leg in legs:
        if dynamic:
            check_marks(leg,params['terrain']=='course')
        steps = weighted.stances(leg, [r['touch'] for r in leg], [r['hitpoint'] for r in leg], hz)
        complete.extend(s for s in steps if s['complete'])
    active = [f for f in frames if f['applied']]
    stats = dict(frames=len(frames), active=len(active), fallback=len(frames)-len(active),
                 distinct=sum(a['surface'] >= 0 and b['surface'] >= 0 and a['surface'] != b['surface']
                              for a,b in (f['legs'] for f in active)),
                 stance=len(held), lost=sum(not r['touch'] for r in held),
                 complete=len(complete), missed=sum(s['firstTouch'] is None for s in complete),
                 noPoint=sum(s['firstHit'] is None for s in complete),
                 reachable=sum(r['reachable'] for r in held),
                 missedReachable=sum(r['reachable'] and not r['hitpoint'] for r in held),
                 activeMissedReachable=sum(bool(r['applied']) and r['reachable'] and not r['hitpoint'] for r in held),
                 recovery=sum(r['recovery'] for r in held),
                 recoveryMiss=sum(r['recovery'] and not r['hitpoint'] for r in held),
                 lateMs=max(((s['firstHit']-s['start'])*1000/hz for s in complete if s['firstHit'] is not None),default=0.),
                 gap=max((abs(r['gap']) for r in held if r['gap'] is not None), default=0.),
                 slip=max((r['slip'] or 0. for r in held), default=0.),
                 penetration=max(r['penetration'] or 0. for r in rows),
                 deficit=max(r['deficit'] or 0. for r in rows),
                 reach=max(r['reach'] for r in rows),
                 eye=max(f['eye'] for f in frames), shiftError=max(f['shiftError'] for f in frames),
                 torsoError=max(f['torsoError'] for f in frames),
                 support=max((r['weight'] for r in rows if r['applied']), default=0.))
    stats['fallbackMissedReachable'] = stats['missedReachable']-stats['activeMissedReachable']
    motion(frames, dynamic, hz, stats)
    limits = dict(reach=anchors.REACH, eye=anchors.EYE, torsoError=.02, shiftError=.02,
                  missedReachable=0, recoveryMiss=0, penetration=anchors.LIMIT)
    if boxes:
        stats.update(full_boxes.stats(rows,held))
        limits.update(boxLost=0, boxPenetration=anchors.LIMIT, liftDeficit=anchors.LIMIT)
    else:
        limits['deficit'] = anchors.LIMIT
    stats['issues'] = [key for key, limit in limits.items() if stats[key] > limit]
    return stats
