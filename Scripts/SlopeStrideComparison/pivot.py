"""Verify paired Unreal reversals before embedding their measured frames in the local viewer."""
import csv
import math
import subprocess
import sys
import uuid
from itertools import groupby
from pathlib import Path

from full_capture import HERE, JOBS, OUT, ROOT, command, encode, fingerprint, verify_job
from report import require

DEST = OUT / 'Pivot'
FIELDS = ('mode hz scenario take panel frame side command input vx x base phase direct valid applied scale alpha '
          'pelx pelz hit hold land rise weight lift cx cy cz aimx aimy aimz desiredz previousz offx offy '
          'hipx hipz kneex kneez anklex anklez ballx bally ballz post pre reach').split()
FLAGS = 'valid applied hit hold land rise'.split()
SHARED = 'frame command input vx x base phase direct valid applied scale alpha pelx pelz'.split()
MATCH = SHARED[:-2] + 'side hit hold land rise weight lift cx cy cz pre'.split()
SPEEDS = dict(run=(300,-300), walk=(150,-150), stop=(300,0), walkrun=(150,300), runwalk=(300,150))


def capture_pivot(hz,unlocked=False):
    require(hz in (60,90), 'expected 60 or 90 Hz')
    job = JOBS / uuid.uuid4().hex
    job.mkdir(parents=True)
    (job/'settings.csv').write_text('25,40,0.35,0.12,0.02')
    before = fingerprint()
    (job/'fingerprint').write_text(before)
    print(f'{hz} Hz · {job.name}',flush=True)
    args = command(job,hz)+['-PivotRun']
    if unlocked:
        args.append('-CompareFootLock')
    test = subprocess.run(args,cwd=ROOT,timeout=600,stdout=subprocess.DEVNULL,
                          stderr=subprocess.STDOUT,creationflags=subprocess.CREATE_NO_WINDOW)
    (job/'exit').write_text(str(test.returncode))
    result = verify_job(job)
    require(before==fingerprint(),'build or assets changed during capture')
    print(f"{result['fullTestPath']} · {result['state']} · {result['warnings']} warnings",flush=True)
    return job


def decode(stream):
    reader = csv.reader(stream)
    require(next(reader,[]) == FIELDS, 'unexpected pivot columns')
    for row in reader:
        mode,hz,scenario,take,panel = row[:5]
        key = mode,int(hz),scenario,int(take),int(panel)
        leg = dict(zip(FIELDS[5:], map(float,row[5:]), strict=True))
        require(all(map(math.isfinite,leg.values())), f'nonfinite frame at row {reader.line_num}')
        require(all(leg[k] in (0,1) for k in FLAGS), f'invalid flag at row {reader.line_num}')
        yield key,leg


def read_panel(key, rows, unlocked=False):
    mode,hz,scenario,take,panel = key
    require(hz in (60,90) and scenario in SPEEDS and panel in (0,1), f'invalid case {key}')
    frames = []
    for n,(_,r) in enumerate(rows):
        i,side = divmod(n,2)
        at = f'{key} frame {i} leg {side}'
        require((r['frame'],r['side'],r['command']) == (i,side,hz), f'frame order or command at {at}')
        require(r['input']==SPEEDS[scenario][i>=hz], f'wrong input at {at}')
        require(abs(r['scale']-(174/168 if mode=='VR' else 1)) < .00001
                and abs(r['alpha']-25/hz) < .00001, f'wrong profile at {at}')
        require((r['phase']==-1 or 0<=r['phase']<=1) and abs(r['direct'])<=1
                and 0<=r['weight']<=1, f'invalid phase or balance at {at}')
        require(r['hit'] and r['applied']==(r['phase']>=0) and 0<=r['reach']<=.99001
                and 0<=r['post']<=180 and 0<=r['pre']<=180, f'invalid solve at {at}')
        require(abs(r['lift']-(r['cz']-r['base'])) < .0001, f'inconsistent input height at {at}')
        if r['applied']:
            load = .5*(1+(r['direct'] if side else -r['direct']))
            require(abs(r['weight']-load) < .0001, f'wrong foot weight at {at}')
        require(not (r['land'] and not r['hold'] or r['rise'] and r['hold'])
                and (r['applied'] or not (r['land'] or r['hold'] or r['rise'])), f'stance at {at}')
        require(abs(r['previousz']+(r['desiredz']-r['previousz'])*25/hz-r['aimz']) < .0001,
                f'wrong final Z filter at {at}')
        if i:
            prev = frames[-1]['legs'][side]
            require(abs(r['previousz']-prev['aimz']) < .0001, f'lost Z history at {at}')
            if r['applied']:
                require(r['land']==(r['hold'] and not prev['hold'])
                        and r['rise']==(prev['hold'] and not r['hold']),f'contact transition at {at}')
            if r['hold'] and not r['land'] and not (unlocked and panel==1):
                require(prev['hold'] and all(abs(r['aim'+k]-prev['aim'+k])<.0001 for k in 'xy'),
                        f'anchor drift at {at}')
        if side:
            require(all(left[k]==r[k] for k in SHARED), f'conflicting legs at {at}')
            frames.append(dict(left,legs=[left,r]))
        else:
            left = r
    require(len(frames)==3*hz and side==1, f'incomplete panel {key}')
    require(all(abs(frames[i]['vx']-speed)<.1 for i,speed in zip((hz-1,-1),SPEEDS[scenario])), f'wrong speed {key}')
    return frames


def check_pair(case,window,duration,unlocked=False):
    a,b = case['panels']
    hz,command = case['hz'],case['command']
    changed = False
    for side in (0,1):
        start = None
        for i,(before,after) in enumerate(zip(a,b,strict=True)):
            u,v = before['legs'][side],after['legs'][side]
            at = f"{case['mode']} {hz} {case['scenario']} take {case['take']} frame {i} leg {side}"
            for name in MATCH:
                require(abs(u[name]-v[name]) < .0001, f'{name} mismatch at {at}')
            if i<command and not unlocked:
                require(u==v, f'control changed at {at}')
            if unlocked or v['hold'] or not v['applied']:
                start = None
            elif v['rise']:
                start = i if command<=i<=command+window*hz else None
            for axis in 'xy':
                expected = 0.
                if start is not None:
                    old = b[start-1]['legs'][side]
                    t = min(1., (i-start)/(duration*hz))
                    expected = (old['ball'+axis]-b[start]['legs'][side]['c'+axis])*(1-t*t*(3-2*t))
                offset = v['off'+axis]
                require(u['off'+axis]==0 and (offset==0 if unlocked else abs(offset-expected)<.0001),
                        f'wrong correction at {at}')
                changed |= i>=command and abs(u['aim'+axis]-v['aim'+axis])>.0001
                for panel,r in enumerate((u,v)):
                    if not r['hold'] or r['land'] or (unlocked and panel==1):
                        require(abs(r['aim'+axis]-r['c'+axis]-r['off'+axis])<.0001, f'wrong target at {at}')
    return changed


def read_job(job,window,duration,unlocked=False):
    verify_job(job)
    panels = {}
    with (job/'pivot.csv').open(encoding='utf-8-sig', newline='') as stream:
        for key,rows in groupby(decode(stream),lambda pair:pair[0]):
            require(key not in panels, f'duplicate panel {key}')
            panels[key] = read_panel(key,rows,unlocked)
    hz, = {key[1] for key in panels}
    cases = []
    changed = False
    for mode in ('VR','Flat'):
        for scenario in SPEEDS:
            for take in range(4 if scenario=='run' else 1):
                key = mode,hz,scenario,take
                require(all(key+(n,) in panels for n in (0,1)), f'missing pair {key}')
                case = dict(mode=mode,hz=hz,scenario=scenario,take=take,command=hz,
                            panels=[panels.pop(key+(n,)) for n in (0,1)])
                if check_pair(case,window,duration,unlocked) and scenario=='run':
                    changed = True
                cases.append(case)
    require(not panels and changed, f'extra panels or identical run targets at {hz} Hz')
    return cases


def summary(case,unlocked=False):
    hz,c = case['hz'],case['command']
    a,b = case['panels']
    reverse = next((i for i in range(c,len(a)) if a[i]['vx']<0),None)
    end = c+round(.7*hz)+1
    for side in (0,1):
        if unlocked:
            detail = 'steady',range(len(a)-hz,len(a))
        else:
            # Use the same measured release frames for both panels, including the direct control.
            detail = 'compensated',[i for i in range(c,end) if (r:=b[i]['legs'][side])['rise'] and (r['offx'] or r['offy'])]
        for panel,frames in enumerate((a,b)):
            leg = [f['legs'][side] for f in frames]
            for window,indices in [('before',range(1,c)), ('change',range(c,end)),
                                   ('after',range(c,len(a))), detail]:
                row = dict(mode=case['mode'],hz=hz,scenario=case['scenario'],take=case['take'],side=side,panel=panel,
                           command=c,firstNegativeFrame=reverse,window=window,frames=len(indices))
                for name,k in [('toeX','ballx'),('targetX','aimx'),('inputX','cx'),('knee','post'),('pelvisZ','pelz')]:
                    value,frame = max(((abs(leg[i][k]-leg[i-1][k]),i) for i in indices),
                                      key=lambda x:x[0],default=(None,None))
                    row[name+'Peak'] = round(value,6) if frame is not None else None
                    row[name+'Frame'] = frame
                if unlocked:
                    drift = [math.hypot(leg[i]['ballx']-leg[i-1]['ballx'],leg[i]['bally']-leg[i-1]['bally'])
                             for i in indices if leg[i]['hold'] and leg[i-1]['hold']]
                    row.update(heldFrames=len(drift),heldPathXY=round(sum(drift),6),
                               heldPeakXY=round(max(drift),6) if drift else None)
                yield row


def publish(jobs,unlocked=False):
    require(len(jobs) in (1,2), 'Usage: pivot.py [--unlocked] --capture | <jobdir> [<jobdir>]')
    current = fingerprint()
    cases = []
    settings = None
    for job in jobs:
        require((job/'fingerprint').read_text().strip()==current, 'build or assets changed')
        params = list(map(float,(job/'settings.csv').read_text(encoding='utf-8-sig').strip().split(',')))
        require(settings is None or settings==params,'different settings at 60 and 90 Hz')
        settings = params
        rate,shorten,window,duration,confirm = settings
        require(rate==25 and shorten==40 and 0<window<=1 and 0<duration<=window and 0<confirm<=window,
                'unexpected profile')
        batch = read_job(job,window,duration,unlocked)
        require(not cases or cases[0]['hz']!=batch[0]['hz'], 'duplicate frequency')
        cases.extend(batch)
    cases.sort(key=lambda c:-c['hz'])
    page = (HERE/'pivot.template').read_text(encoding='utf-8')
    require(page.count('__PIVOT_DATA__')==1, 'missing or duplicated data token')
    html = page.replace('__UNLOCKED__',encode(unlocked)).replace('__PIVOT_DATA__',encode(cases))
    for token,value in [('__CONFIRM_MS__',confirm),('__WINDOW_MS__',window),('__FADE_MS__',duration)]:
        html = html.replace(token,str(round(value*1000)))
    rows = [r for case in cases for r in summary(case,unlocked)]
    dest = OUT/'LockPivot' if unlocked else DEST
    dest.mkdir(parents=True,exist_ok=True)
    with (dest/'Summary.csv').open('w',encoding='utf-8',newline='') as out:
        writer = csv.DictWriter(out,fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)
    (dest/'index.html').write_text(html,encoding='utf-8')
    print(f"{len(cases)} verified pairs, {sum(len(c['panels'][0]) for c in cases)} paired frames")


if __name__=='__main__':
    unlocked = sys.argv[1:2]==['--unlocked']
    args = sys.argv[2:] if unlocked else sys.argv[1:]
    publish([capture_pivot(hz,unlocked) for hz in (90,60)] if args==['--capture'] else [Path(arg) for arg in args],unlocked)
