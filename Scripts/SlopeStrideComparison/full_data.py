"""Decode, validate and pair one measured course. Do not repair inconsistent traces."""
from functools import lru_cache
from itertools import groupby
import json
import math

import anchors
import full_motion
import full_sources
import ik
import report
import weighted
from full_capture import CLOCKS, box_modes, box_options, box_mask, require

MATCH = set(weighted.INPUT + weighted.TARGET + [
    'notifies','rebuilt','direct','validcurve','prevground','ground','free','offset','hasrange',
    'viewsupport','reason','surface','surfacez','sweepid','floorid','reference','annotation','grounded',
    'sweepstate','sweepnz','edgeid'
])
SHARED = report.COMMON + ('balance used direct rebuilt notifies validcurve y sync base inputpelvis normalx normaly normalz '
                          'plane eyex eyey socketx sockety socketz strideoffset').split()
BOX_COLUMNS = ('boxmode,sweeps,rays,boxx,boxy,boxz,boxqx,boxqy,boxqz,boxqw,ex,ey,ez,'
               'finalx,finaly,finalz,finalqx,finalqy,finalqz,finalqw,impactx,impacty,impactz,nx,ny,nz,traceoffset')
# Panels using the same stride sample the same pose. Hits and anchors depend on the solver.
BOX_INPUT = (set(anchors.PAIR_INPUT) - {'hit','bottom','split','continuous'}) | set((
    'frame side balance used direct rebuilt notifies validcurve strideoffset markland marklift prevphase '
    'land rise hold floorid reference annotation grounded viewsupport ex ey ez traceoffset').split())
COURSE_INPUT = set(('frame side scale hz pitch grade floorz normalx normaly normalz plane floorid grounded '
                    'feetalpha bodyalpha cutoff viewsupport ex ey ez traceoffset').split())


def check_schema(header,hz,steady,boxes=False,shortening=False,finalz=False,lead=False,pair=False):
    with (weighted.OUT / f'Capture{hz}.csv').open(encoding='utf-8-sig') as source:
        expected = next(source).strip() + ',used,direct,rebuilt,notifies,validcurve'
    if not steady:
        expected += ',surface,surfacez,sweepid,floorid,reason,reference,annotation,grounded,sweepstate,sweepnz,edgeid'
    elif boxes:
        expected += ',sweepstate,sweepnz,sweepid,edgeid,surfacez'
    if boxes:
        expected += ','+BOX_COLUMNS
    if shortening:
        expected += ',pelvisadjust,releasez,pelvisrequest,releasebase'
    if finalz:
        expected += ',desiredz,previousz,filterz'
    if lead:
        expected += ',leadangle,leadoffset'
    if pair:
        expected += ',blendstride'
    require(header==expected and len(header.split(','))==len(set(header.split(','))), 'invalid recording columns')


def check_pair(left,right):
    require(all(left[k]==right[k] for k in SHARED), 'conflicting samples')
    if 'leadangle' in left:
        require(all(left[k]==right[k] for k in ('leadangle','leadoffset')), 'conflicting foot lead')
    require(left['load']==-right['load'] and abs(right['load']-right['balance'])<1e-6,'wrong raw load')
    require(abs(left['phase']-left['sync'])<1e-6,'wrong phase')


@lru_cache(maxsize=1)
def original(hz):
    groups = {}
    with (weighted.OUT / f'Capture{hz}.csv').open(encoding='utf-8-sig') as source:
        header = next(source).strip()
        for row in source:
            name = row.partition(',')[0]
            if name.endswith('_2'):
                groups.setdefault(name, []).append(row.strip())
    require(len(groups) == 36, 'incomplete C controls')
    return header, groups


def check_grade(rows, lines, header, label, mode, hz):
    if mode == 0:
        fields, groups = original(hz)
        require(header.startswith(fields+','), 'control schema changed')
        ref = groups[label]
        require(len(lines) == len(ref), 'control length')
        for n, (line, old) in enumerate(zip(lines, ref)):
            require(line.startswith(old + ','), f'{label} C mismatch at {n//2}, leg {n%2}')
    for side in (0,1):
        leg = rows[side::2]
        if leg[0].get('boxmode'):
            land,rise = leg[0]['markland'],leg[0]['marklift']
            if 'pelvisadjust' in leg[0]:
                peak = max(leg,key=lambda r:r['inputlift'])
                require(peak['inputlift'] <= peak['scale'] or not peak['hold'],
                        f'stance includes peak swing on side {side}')
            for i,r in enumerate(leg):
                a,b = r['prevphase'],r['sync']
                require(0 <= a <= 1 and 0 <= b <= 1 and 0 < (b-a)%1 < .5
                        and (not i or a == leg[i-1]['sync']), f'phase history {i}')
                require((r['markland'],r['marklift']) == (land,rise)
                        and r['land']==anchors.crossed(a,b,land) and r['rise']==anchors.crossed(a,b,rise)
                        and r['hold']==((b-land)%1 < (rise-land)%1), f'stance events {i}')
            continue
        anchors.check_leg(leg, (leg[0]['markland'], leg[0]['marklift']))
        anchors.check_motion(leg)


def check_layout(layout, p):
    terrain = p['terrain']
    if terrain == 'slope':
        face, = layout
        pitch = math.degrees(math.atan2(face['z1']-face['z0'],face['x1']-face['x0']))
        require(abs(pitch-p['grade']) < 1e-5, 'incorrect plane')
        return
    stairs = terrain == 'stairs'
    require(len(layout) == p['count'] + (21 if terrain=='course' else 2 if stairs else 1), 'incorrect course length')
    def within(value, key):
        lo, hi = p[key]
        require(lo-1e-5 <= value <= hi+1e-5, 'out of range '+key)
    last = p['speed'] * (1 + 4/3)
    for i, face in enumerate(layout[1:1+p['count']],1):
        within(face['x1'] - face['x0'], 'depth')
        if stairs:
            require(abs(last-face['x0']) < 1e-5 and face['z0'] == face['z1'], 'broken tread')
            within((face['z0'] - layout[i-1]['z0'])*(-1 if p['down'] else 1),'height')
        else:
            within(face['left'] - last,'gap')
            within((face['z0']+face['z1'])/2,'height')
            within(face['pitch'],'tilt')
            require(-1e-5 <= min(face['z0'],face['z1']) and max(face['z0'],face['z1']) <= 45.00001,'tilted edge')
        last = face['right']
    if terrain == 'course':
        section = p['section']
        x,z = last+section,0.
        require(abs(layout[0]['x1']-x)<1e-5 and abs(layout[0]['z1'])<1e-5, 'incorrect approach')
        # Adjacent boxes may overlap underground. Their walkable faces must meet on the surface.
        angles = [*range(5,46,5),0,*range(-45,0,5),0]
        for i,(face,angle) in enumerate(zip(layout[1+p['count']:],angles,strict=True),1):
            require(abs(face['pitch']-angle)<1e-5 and abs(face['x0']-x)<1e-5 and abs(face['z0']-z)<1e-5,
                    f'broken hill joint at section {i}')
            x += section
            z += section * math.tan(math.radians(angle))
            if i==len(angles):
                x += p['speed'] * (1 + 4/3)
            require(abs(face['x1']-x)<1e-5 and abs(face['z1']-z)<1e-5, f'incorrect hill face at section {i}')


def check_stride_curve(frames, percent):
    # Scale the four keys first. Interpolating the original curve and then scaling gives a different result.
    keys = [v*(1-percent*i/300) for i,v in enumerate(report.CURVES['A'])]
    for i,f in enumerate(frames):
        grade = min(45.,abs(f['grade']))
        k = min(2,int(grade/15))
        value = keys[k] + (keys[k+1]-keys[k])*(grade/15-k)
        require(abs(f['factor']-value) < 1e-6, f'stride curve at {i}')


def read_case(job, index, p, mask):
    stem = job / str(index)
    hz, steady = p['hz'], p['terrain']=='slope'
    boxes = p.get('boxes',False)
    shortening = 'shorten' in p
    finalz = p.get('finalz',False)
    lead = p.get('lead',False)
    strideab = p.get('strideab',False)
    lockab = p.get('lockab',False)
    pair = strideab or lockab
    if boxes:
        modes = box_modes(*box_options(p))
        require(mask==box_mask(*box_options(p)), 'incorrect box mode mask')
    expected = set(modes) if boxes else {i for i in range(4) if mask & (1<<i)}
    panels, endings, samples = {}, {}, {}
    layout = None
    for line in stem.with_suffix('.ends').read_text(encoding='utf-8-sig').splitlines():
        key,outcome,offset,end,x,z,geo = line.split(',',6)
        k = int(key)
        require(k in expected and k not in endings and float(offset)==float(p['offset']), 'invalid mode or offset')
        faces = json.loads(geo)
        require(layout is None or layout == faces,'different surfaces')
        layout = faces
        endings[k] = (outcome,float(end),float(x),float(z))
    require(endings.keys()==expected,'missing course outcome')
    check_layout(layout,p)
    with stem.with_suffix('.sources').open(encoding='utf-8-sig') as f:
        for line in f:
            mode,frame,payload = line.split(',',2)
            key = int(mode),int(frame)
            require(key not in samples, 'duplicate sources')
            samples[key] = json.loads(payload)
    with stem.with_suffix('.csv').open(encoding='utf-8-sig') as f:
        header = next(f).strip()
        keys = header.split(',')
        check_schema(header,hz,steady,boxes,shortening,finalz,lead,pair)
        for name,group in groupby(f,lambda s:s.partition(',')[0]):
            mode = int(name.split('_')[-1])-2
            label = ik.label((p['mode'],p['speed'],p.get('grade',0)))
            require(mode in expected and mode not in panels and name==f'{label}_{mode+2}', 'wrong trial '+name)
            panel = modes.index(mode) if boxes else None
            foot_rate,body_rate = ik.RATES[p['mode']]
            tuned = lead and (pair or panel==2)
            if tuned:
                foot_rate = p['rate']
            lines = list(group)
            require(len(lines)>0 and len(lines)%2==0 and (not steady or len(lines)==8*hz), 'truncated trial')
            rows = [dict(zip(keys[1:],map(float,line.split(',')[1:]),strict=True)) for line in lines]
            frames = []
            for n,row in enumerate(rows):
                i,side = divmod(n,2)
                require(all(math.isfinite(v) for v in row.values()), 'nonfinite recording')
                require((row['frame'],row['side'],row['hz'])==(i,side,hz), 'invalid frame index')
                if boxes:
                    require(row['boxmode']==(2 if shortening else panel), 'wrong box mode')
                if shortening and not finalz and panel==0:
                    require(row['pelvisadjust']==row['releasez']==row['pelvisrequest']==row['releasebase']==0.,
                            'Box Max control changed')
                require(abs(row['scale']-(174/168 if p['mode']=='VR' else 1)) < .000001, 'wrong scale')
                require(abs(row['feetalpha']-foot_rate/hz)<1e-6 and abs(row['bodyalpha']-body_rate/hz)<1e-6, 'profile changed')
                if steady:
                    row.update(surface=0,reason=0)
                    require(abs(row['cmps']-p['speed']) < .1 and abs(row['pitch']-p['grade'])<.02, 'off course')
                if side:
                    left = rows[n-1]
                    check_pair(left,row)
                    frames.append(dict(left,legs=[left,row],sources=samples.pop((mode,i))))
            if steady:
                check_grade(rows,lines,header,name,mode,hz)
            if shortening:
                percent = p['baseline'] if lead and not tuned else p['shorten']
                check_stride_curve(frames,percent if finalz or panel==2 else 0)
            outcome,end,bx,bz = endings[mode]
            require(outcome in ('complete','blocked'), 'incomplete course')
            if p['terrain']=='course':
                require(abs(layout[-1]['x0'] + p['section'] - end) < 1e-5, 'incorrect hill finish')
            if outcome=='blocked':
                require(not steady and frames[-1]['x']<end and len(frames)>=hz and
                        abs(frames[-1]['x']-frames[-hz]['x'])<=.01 and math.isfinite(bx+bz), 'unverified blockage')
            elif not steady:
                require(frames[-1]['x']>=end-.00001 and frames[-2]['x']<end, 'missed course exit')
            clock = p['clock'] if boxes else CLOCKS[mode]
            offset = (lambda f:f['leadoffset']) if lead else float(p['offset']) if mode>1 else 0.
            full_sources.validate(frames,offset,clock,steady)
            if pair:
                full_motion.check_blend_stride(frames,filtered=strideab and panel==0)
            stats = full_motion.analyze(frames,layout,p,smooth=shortening and (finalz or panel!=0),
                                        direct_xy=lead or (finalz and panel!=0),filter_z=lead or (finalz and panel==2),
                                        lead=lead and (pair or panel!=0),unlocked=lockab and panel==1)
            panels[mode] = dict(frames=frames,outcome=outcome,stats=stats,block=[bx,bz] if outcome=='blocked' else None)
    require(not samples and panels.keys()==expected, 'incomplete or extraneous data')
    return layout,panels


def check_trace_pair(before,after):
    # The probe now records the height of steep end faces even when they are not support.
    fields = weighted.INPUT + ['targetx','targety','used','notifies','surface',
                               'sweepid','floorid','reference','annotation','grounded','viewsupport']
    require(before['outcome']==after['outcome'] and before['block']==after['block'], 'different course outcome')
    for i,(a,b) in enumerate(zip(before['frames'],after['frames'],strict=True)):
        require(a['sources']==b['sources'], f'different animation at {i}')
        for u,v in zip(a['legs'],b['legs'],strict=True):
            require(all(u[k]==v[k] for k in fields), f'different trace inputs at {i}')
            if v['edgeid']>=0:
                require(u['surface']==-1 and abs((v['targetz']-u['targetz'])-(v['surfacez']-u['surfacez']))<1e-6,
                        f'different edge clearance at {i}')
            else:
                require(u['surfacez']==v['surfacez'] and u['targetz']==v['targetz'], f'different target height at {i}')


def compare(panels, lockab=False):
    base = panels[0]['frames']
    sample = base[0]['legs'][0]
    boxes = 'boxmode' in sample
    lead = 'leadoffset' in sample
    pair = 'blendstride' in sample
    require(not lockab or pair, 'missing Stride input for lock comparison')
    if pair:
        require(len(panels)==2, 'expected a pair of recordings')
    strideab = pair and not lockab
    mixed_stride = 'pelvisadjust' in sample and 'filterz' not in sample
    def source(f):
        if boxes and not lead:
            return f['sources']
        return [{k:v for k,v in s.items() if k not in ('shifted','refShifted','shiftedTime')} for s in f['sources']]
    for n,panel in enumerate(panels[1:],1):
        data = panel['frames']
        direction = int(mixed_stride and n==2)
        if lead and n==2:
            # The user may set either curve shorter, or keep the same stride and change only the rate.
            change = max((a['factor']-b['factor'] for a,b in zip(base,data)),key=abs)
            direction = (change > 0) - (change < 0)
        fields = (COURSE_INPUT if direction else BOX_INPUT if boxes else MATCH).intersection(sample)
        if lockab:
            # Following the pose changes the box hit, angle and shifted samples, not the incoming animation.
            fields.discard('used')
            fields.difference_update(('cx','cy','hx','hy'))
            fields.update(sample.keys() & {'blendstride','landphase','landx','landy','landz','boxqx','boxqy','boxqz','boxqw'})
        elif strideab:
            # The same C++ stride feeds two different blends. Pose and contact timing may diverge.
            fields = (COURSE_INPUT | {'factor','stride','rate','run','strideoffset'}).intersection(sample)
        elif lead:
            fields.discard('used')
            if n==2:
                fields.discard('feetalpha')
            if not direction:
                fields.add('leadangle')
        if boxes:
            require(panel['block']==panels[0]['block'], 'different blockage')
        for i,(a,b) in enumerate(zip(base,data)):
            if (a['x'],a['y'],a['base'],a['cmps']) != (b['x'],b['y'],b['base'],b['cmps']):
                require(not boxes, f'different box course trajectory at {i}')
                panel.update(outcome='diverged',divergedAt=i)
                break
            if direction:
                require(b['stride']>=0 and direction*(a['stride']-b['stride']) >= -1e-5, f'wrong stride change at {i}')
                if 'grounded' not in a:
                    require(abs(a['stride']*b['factor']-b['stride']*a['factor']) < 1e-5,
                            f'steady stride mismatch at {i}')
            elif not strideab:
                require(source(a)==source(b), f'player mismatch at {i}')
            if lockab:
                # Centering can add a tiny common XY translation. Keep raw pose and relative geometry strict.
                for axis in 'xy':
                    delta = [v[k]-u[k] for u,v in zip(a['legs'],b['legs'])
                             for k in ('c'+axis,'h'+axis)]
                    require(max(map(abs,delta)) < 1e-5 and max(delta)-min(delta) < 3e-9,
                            f'centered pose {axis} mismatch at {i}')
            for u,v in zip(a['legs'],b['legs']):
                for key in fields:
                    require(u[key]==v[key], f'{key} mismatch at {i}')
        else:
            require(len(data)==len(base) and panel['outcome']==panels[0]['outcome'], 'inconsistent terminal state')
            # Flat treads and level courses never exercise a nonzero slope key.
            if direction and any(abs(a['factor']-b['factor']) > 1e-5 and a['stride'] > 0 for a,b in zip(base,data)):
                require(any(direction*(a['stride']-b['stride']) > 0 for a,b in zip(base,data)), 'stride did not respond to slope')
