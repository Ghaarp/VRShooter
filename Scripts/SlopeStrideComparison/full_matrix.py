"""Reproduce the verification courses or summarize them without starting Unreal."""
import argparse
import csv
from collections import Counter

import ik
from full_capture import capture, encode, fingerprint, parameters, require
from full_library import catalog, panel_data, publish


def conditions(hz, offset, slopes):
    for mode,speed,grade in ik.CASES:
        p = dict(mode=mode,speed=speed,hz=hz,clock='clip',offset=offset)
        if slopes:
            yield parameters(dict(p,terrain='slope',grade=grade))
        elif not grade:
            for down in (True,False):
                yield parameters(dict(p,terrain='stairs',depth=[36,36],height=[15,15],count=8,down=down))
            yield parameters(dict(p,terrain='blocks',depth=[30,70],height=[6,30],gap=[20,90],
                                  tilt=[-18,18],count=7,seed=99 if speed==150 else 375))


def measures(available,p):
    clip,game = (available[encode(dict(p,clock=c))] for c in ('clip','game'))
    require(clip['panels'][:2]==game['panels'][:2] and clip['layout']==game['layout']
            and not clip['diverged'] and not game['diverged'],'different controls')
    for tag,h in zip(('C','C+','C++ clip','C++ game'),[*clip['panels'],game['panels'][2]]):
        panel = panel_data(h)
        frames = panel['frames']
        stats = panel['stats']
        stats['issues'] = ','.join(stats['issues'])
        reasons = Counter(int(f['reason']) for f in frames)
        yield dict(terrain=p['terrain'],mode=p['mode'],hz=p['hz'],speed=p['speed'],
                   grade=p.get('grade'),down=p.get('down'),seed=p.get('seed'),variant=tag,
                   offset=p['offset'] if tag.startswith('C++') else '',outcome=panel['outcome'],
                   **stats,rawError=max(abs(f['rebuilt']-f['balance']) for f in frames),
                   minBalance=min(f['used'] for f in frames),maxBalance=max(f['used'] for f in frames),
                   causes=encode({k:v for k,v in reasons.items() if k}),panel=h)


def matrix(offset, simulate, dest):
    cases = []
    for hz in (90,60):
        for slopes in (True,False):
            group = list(conditions(hz,offset,slopes))
            if simulate:
                publish(capture([(p,15) for p in group]))
            cases.extend(group)
    build = fingerprint()
    available = {encode(r['params']):r for r in reversed(list(catalog())) if r['build']==build}
    rows = [row for p in cases for row in measures(available,p)]
    with open(dest,'x',encoding='utf-8',newline='') as stream:
        writer = csv.DictWriter(stream,rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)
    print(len(cases),'conditions,',len(rows),'recordings')


if __name__=='__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('offset', help='signed offset for both clocks')
    parser.add_argument('dest', help='new summary CSV')
    parser.add_argument('--simulate',action='store_true',help='run the full verification matrix in Unreal')
    args = parser.parse_args()
    matrix(args.offset,args.simulate,args.dest)
