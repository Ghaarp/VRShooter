"""Reconstruct the physical footprint from measured transforms, independently of the toe."""
import math
from itertools import pairwise

import anchors
from report import require


def axes(r, name):
    x,y,z,w = (r[name+'q'+k] for k in 'xyzw')
    require(abs(x*x+y*y+z*z+w*w-1) < 1e-5, f'invalid {name} rotation')
    return ((1-2*(y*y+z*z), 2*(x*y+z*w), 2*(x*z-y*w)),
            (2*(x*y-z*w), 1-2*(x*x+z*z), 2*(y*z+x*w)),
            (2*(x*z+y*w), 2*(y*z-x*w), 1-2*(x*x+y*y)))


def lower_edge(r, basis):
    # The XZ projection is the sum of three line segments. Traverse the lower
    # hull from left to right, adding each segment in order of increasing slope.
    x, z = r['finalx'], r['finalz']
    directions = []
    for k,(dx,_,dz) in zip('xyz',basis):
        half = r['e'+k]
        if dx < 0 or (dx == 0 and dz < 0):
            half = -half
        x -= dx*half
        z -= dz*half
        if dx:
            directions.append((dz/dx, 2*dx*half, 2*dz*half))
    edge = [(x,z)]
    for _,dx,dz in sorted(directions):
        x += dx
        z += dz
        edge.append((x,z))
    return edge


def gap_over(edge, left, right, x0, z0, grade):
    """Signed vertical clearance against a bounded line. A minimum is at a clipped endpoint."""
    best = math.inf
    for (a,za),(b,zb) in pairwise(edge):
        lo, hi = max(a,left), min(b,right)
        if lo > hi or b == a:
            continue
        slope = (zb-za)/(b-a)
        x = lo if slope >= grade else hi
        best = min(best, za+(x-a)*slope-z0-(x-x0)*grade)
    return best


def clearance(r, basis, layout):
    edge = lower_edge(r,basis)
    half_y = sum(abs(axis[1])*r['e'+k] for k,axis in zip('xyz',basis))
    top = end = math.inf
    for face in layout:
        a,b = face['x0'],face['x1']
        left,right = face.get('left',a),face.get('right',b)
        if left > edge[-1][0] or right < edge[0][0]:
            continue
        # All generated courses span the entire footprint laterally.
        if 'y' in face:
            require(abs(r['finaly']-face['y'])+half_y <= face['extent'][1], 'footprint outside course width')
        za,zb = face['z0'],face['z1']
        slope = (zb-za)/(b-a)
        top = min(top,gap_over(edge,a,b,a,za,slope))
        if slope > 0 and right > b:
            end = min(end,gap_over(edge,b,right,b,zb,-1/slope))
        if slope < 0 and left < a:
            end = min(end,gap_over(edge,left,a,a,za,-1/slope))
    gap = min(top,end)
    require(math.isfinite(gap), 'no terrain under footprint')
    return gap, abs(top) <= anchors.LIMIT and gap >= -anchors.LIMIT


def bottom(r, name, basis):
    return r[name+'z'] - sum(abs(axis[2])*r['e'+k] for k,axis in zip('xyz',basis))


def measure(r, layout, dynamic, i, unlocked=False):
    mode = r['boxmode']
    grounded = r['grounded'] if dynamic else 1
    require(mode in (0,1,2) and r['sweeps'] == grounded and r['rays'] == int(dynamic and not mode),
            f'box query count at {i}')
    require(min(r['ex'],r['ey'],r['ez']) > 0, f'invalid box extent at {i}')
    original, final = axes(r,'box'),axes(r,'final')
    for j,k in enumerate('xy'):
        require(abs(r['final'+k]-r['foot'+k]-final[1][j]*r['traceoffset']) < .002, f'final box {k} at {i}')
        if unlocked and grounded:
            ankle = r['c'+k]-r['d'+k]
            require(abs(r['box'+k]-ankle-original[1][j]*r['traceoffset']) < .002, f'pose sweep {k} at {i}')
    require(abs(bottom(r,'final',final)-r['ballz']) < .002, f'final box height at {i}')
    if r['sweepstate'] in (0,3):
        require(abs(math.hypot(r['nx'],r['ny'],r['nz'])-1) < .001 and abs(r['nz']-r['sweepnz']) < 1e-5,
                f'impact normal at {i}')
        if not mode or r['applied']:
            for j,k in enumerate('xy'):
                ankle = r['target'+k] if mode else r['c'+k]-r['d'+k]
                require(abs(r['box'+k]-ankle-original[1][j]*r['traceoffset']) < .002, f'sweep box {k} at {i}')
        z = bottom(r,'box',original)
        if r['hit']:
            require(abs(z-r['bottom']) < .002, f'box bottom at {i}')
        if mode:
            require(abs(z-r['surfacez']) < .002, f'box surface at {i}')
    r['boxgap'],r['boxtouch'] = clearance(r,final,layout)
    r['liftDeficit'] = None if r['hold'] else max(0.,r['body']+max(0.,r['inputlift'])-r['ballz'])


def trial_ground(r, previous, i, unlocked=False):
    edge = r['sweepstate'] == 3
    require((edge and r['edgeid'] == r['sweepid'] and r['surface'] == -1) or
            (r['hit'] and r['surface'] == r['sweepid'] and r['edgeid'] == -1), f'box contact at {i}')
    if not r['anchored']:
        if r['hold']:
            reference = 'c' if unlocked else 'land'
            require(edge and all(abs(r['aim'+k]-r[reference+k]) < 1e-5 for k in 'xy'), f'pending stance at {i}')
        lift = max(0.,r['inputlift'])
        target = r['surfacez'] + lift if r['boxmode'] == 1 else max(r['surfacez'],r['body']+lift+r.get('releasez',0.))
        require(abs(r.get('desiredz',r['aimz'])-target) < 1e-5, f'box swing at {i}')
    if edge:
        return previous['ground'] if previous and previous['applied'] else r['plane']
    return r['surfacez']


def stats(rows, held):
    return dict(boxLost=sum(not r['boxtouch'] for r in held),
                boxPenetration=max(0.,-min(r['boxgap'] for r in rows)),
                liftDeficit=max(r['liftDeficit'] or 0. for r in rows))
