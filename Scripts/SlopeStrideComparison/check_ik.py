"""Focused checks against the real capture plus disposable in-memory counterexamples."""
import csv
import math
import sys
from itertools import groupby

from ik import CASES, OUT, check_pass, evaluate, label, references, stance
from report import samples


def input_events():
    # Clipped stance at each end, a plateau before lift-off, a lost target and a direct exit.
    heights = [0, 2, 1, .2, .5, .5, .9, 2, .1, 2, .3]
    legs = [dict(lift=z, contact=z <= 1, planted=z <= 1 and i != 4) for i, z in enumerate(heights)]
    states, anchors, e = stance(legs)
    assert e == {'land': [2, 8, 10], 'rise': [6, 9], 'off': [1, 7, 9], 'loss': [4]}
    assert states == ['partial', 'swing', 'hold', 'hold', 'hold', 'hold', 'rise', 'swing', 'hold', 'swing', 'partial']
    assert anchors == [None, None, 2, 2, 2, 2, 2, None, 8, None, 10]


def checked(hz, prefix):
    controls = references(hz)
    chosen = [case for case in CASES if case[1] == 300 and abs(case[2]) == 35]
    with (OUT / f'{prefix}{hz}.csv').open(newline='', encoding='utf-8-sig') as source:
        for name, group in groupby(csv.DictReader(source), lambda row: row['trial'].rsplit('_', 1)[0]):
            if name not in {label(c) for c in chosen}:
                continue
            case = next(c for c in chosen if label(c) == name)
            rows = list(group)
            ref = controls[name]
            def run(records, control=ref):
                return evaluate(records, case, hz, control)

            result = run(rows)
            assert all('error' not in result[m] for m in range(8))
            stock = samples(rows[:8*hz])
            for side in range(2):
                leg = result[0]['legs'][side]
                records = stock[side::2]
                for i, r in enumerate(records):
                    slope = math.tan(math.radians(case[2]))
                    floor = 2000 + 12 / math.cos(math.radians(case[2])) + slope * r['ballx']
                    assert abs(leg['gap'][i] - (r['ballz'] - floor)) < .01
                    j = leg['anchor'][i]
                    if j is not None:
                        a = records[j]
                        drift = math.dist((a['ballx'], a['bally']), (r['ballx'],r['bally']))
                        assert abs(drift - leg['drift'][i]) < .0001
            chosen.remove(case)
            if case[2] < 0:
                continue
            # A fully bypassed trial can have missing sweeps without suspension or history lag.
            free = samples(rows[-8*hz:])
            for r in free:
                r.update(hit=0., bottom=0., planted=0., split=0., suspended=0.)
            check_pass(free, hz, case, 7)
            assert not any(r['planted'] for r in free)
            for margin in (-.001, 0., .001):
                free[0].update(hit=1., bottom=0., planted=free[0]['contact'], split=float(margin>0))
                free[1].update(hit=1., bottom=free[1]['cutoff'] + margin, planted=free[1]['contact'], split=float(margin>0))
                for r in free[:2]:
                    r.update(request=r['bottom'], smooth=r['bottom'])
                check_pass(free, hz, case, 7)
            # Copy bad rows and ensure both controls and neighboring trials survive as intended.
            if case[0] == 'VR':
                assert result[0]['stats']['suspended'] > 0 and result[4]['stats']['suspended'] == 0
                assert all('error' in t for t in run(rows, None).values())
                n = 8 * hz
                bad = rows.copy()
                bad[n+2] = bad[n]
                bad[2*n] = dict(bad[2*n], ballz='nan')
                bad[3*n] = dict(bad[3*n], feetalpha='0')
                bad[4*n] = dict(bad[4*n], suspended='1')
                del bad[5*n]
                corrupted = run(bad)
                assert [m for m in range(8) if 'error' in corrupted[m]] == [1,2,3,4,5,6,7]
                assert corrupted[6]['error'] == 'missing or invalid guard control'
                assert 'error' not in run(rows[:n] + rows[2*n:])[6]
                assert run(rows) == result
    assert not chosen
    print(f'{hz} Hz geometry, anchors, thresholds, missing targets, invalid controls and recovery passed')


if __name__ == '__main__':
    input_events()
    for rate in (60, 90):
        checked(rate, sys.argv[1] if len(sys.argv) > 1 else 'Run')
