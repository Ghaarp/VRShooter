"""Freeze phase marks from a separate dense animation capture before the paired tests."""
import csv
import math
from itertools import groupby
from statistics import median

import ik
import report
from report import require

OUT = ik.OUT.with_name('AnchoredSlopeIK')


def phase_median(samples):
    ref = samples[0]
    return median(ref + (s - ref + .5) % 1 - .5 for s in samples) % 1


def events(leg, band):
    # Reuse the retrospective detector only on the independent recording.
    rows = [dict(lift=r['inputlift'], contact=r['inputlift'] <= band, planted=True) for r in leg]
    found = ik.stance(rows)[2]
    require(len(found['rise']) >= 2, 'insufficient complete cycles')
    land, rise = [], []
    for i in found['land']:
        a, b = leg[i-1], leg[i]
        t = (a['inputlift'] - band) / (a['inputlift'] - b['inputlift'])
        land.append((a['sync'] + t * ((b['sync'] - a['sync']) % 1)) % 1)
    for i in found['rise']:
        # The final ascending interval brackets the first positive difference.
        a, b = leg[i-1]['sync'], leg[i]['sync']
        rise.append((a + ((b - a) % 1) / 2) % 1)
    return land, rise


def extract(folder=OUT):
    ik.check_result(folder / 'Samples', 'AnchoredSlopeIK')
    cases = {ik.label(c): c for c in ik.CASES}
    source = {}
    with (folder / 'Samples.csv').open(encoding='utf-8-sig', newline='') as stream:
        for trial, group in groupby(csv.DictReader(stream), lambda r: r['trial']):
            name = trial.removesuffix('_0')
            require(trial == name + '_0' and name in cases and name not in source, f'unexpected sample {trial}')
            rows = report.samples(group)
            case = cases[name]
            report.validate(rows, 270, *case, 'A', allow_misses=True)
            require(all(abs(r['sync']-r['phase']) <= 1e-6 and abs(r['inputlift']-r['lift']) <= 1e-6
                        for r in rows), f'inconsistent sampled pose {name}')
            band = 174/168 if case[0] == 'VR' else 1
            source[name] = median(r['stride'] for r in rows), [events(rows[s::2], band) for s in (0, 1)]
    require(source.keys() == cases.keys(), 'missing independent condition')
    for name, (mode, speed, grade) in cases.items():
        # Both directions share the same effective stride for the saved unsigned curve.
        stride, legs = source[name]
        other_stride, opposite = source[ik.label((mode, speed, -grade))]
        require(math.isclose(stride, other_stride, abs_tol=1e-5), f'stride mismatch {name}')
        marks = [phase_median(a + b) for leg, other in zip(legs, opposite) for a, b in zip(leg, other)]
        for land, rise in zip(marks[::2], marks[1::2]):
            require(0 < (rise-land) % 1 < 1, f'degenerate phases {name}')
        yield [name, stride, *marks]


if __name__ == '__main__':
    frozen = list(extract())
    with (OUT / 'marks.csv').open('w', encoding='ascii', newline='') as out:
        csv.writer(out).writerows(frozen)
    print(f'{len(frozen)} conditions annotated for both legs')
