"""Focused tests for the two-panel reversal replay and its measured release windows."""
import csv
import io
import tempfile
import unittest
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

import pivot


def fixture(hz):
    rows = []
    for i in range(3*hz):
        for side in (0,1):
            r = dict.fromkeys(pivot.FIELDS,0)
            speed = 300 if i<hz else -300
            r.update(mode='VR',hz=hz,scenario='run',frame=i,command=hz,input=speed,vx=speed,scale=174/168,
                     alpha=25/hz,side=side,applied=1,hit=1,valid=1,weight=.5,
                     hold=int(i<=hz),rise=int(i==hz+1),cx=8 if side==0 and i>hz else 0)
            r['ballx'] = r['aimx'] = r['cx']
            rows.append(r)
    return rows


def decode(rows,panel=0,unlocked=False):
    stream = io.StringIO()
    writer = csv.DictWriter(stream,fieldnames=pivot.FIELDS)
    writer.writeheader()
    writer.writerows(rows)
    stream.seek(0)
    return pivot.read_panel(('VR',rows[0]['hz'],'run',0,panel),pivot.decode(stream),unlocked)


def pair(hz):
    a = decode(fixture(hz))
    b = deepcopy(a)
    for i in range(hz+1,2*hz):
        t = min(1.,(i-hz-1)/(.12*hz))
        offset = -8*(1-t*t*(3-2*t))
        for r in (b[i],b[i]['legs'][0]):
            r.update(offx=offset,aimx=8+offset,ballx=8+offset)
    return dict(mode='VR',hz=hz,scenario='run',command=hz,take=0,panels=[a,b])


class Pivot(unittest.TestCase):
    def test_isolated_capture(self):
        with tempfile.TemporaryDirectory() as folder, patch.object(pivot,'JOBS',Path(folder)), patch('builtins.print'), \
                patch.object(pivot,'fingerprint',return_value='build'), \
                patch.object(pivot.subprocess,'run') as launch, patch.object(pivot,'verify_job') as verify:
            launch.return_value.returncode = 0
            verify.return_value = dict(fullTestPath='FullRangeFootSupport',state='Success',warnings=0)
            job = pivot.capture_pivot(90)
            self.assertEqual(launch.call_args.args[0],pivot.command(job,90)+['-PivotRun'])
            self.assertEqual((job/'exit').read_text(),'0')
            self.assertEqual((job/'fingerprint').read_text(),'build')
            self.assertEqual((job/'settings.csv').read_text(),'25,40,0.35,0.12,0.02')
            verify.assert_called_once_with(job)
            job = pivot.capture_pivot(90,True)
            self.assertEqual(launch.call_args.args[0],pivot.command(job,90)+['-PivotRun','-CompareFootLock'])
            verify.side_effect = ValueError('rejected report')
            with self.assertRaisesRegex(ValueError,'rejected report'):
                pivot.capture_pivot(60)

    def test_release_and_summary(self):
        for hz in (60,90):
            case = pair(hz)
            self.assertTrue(pivot.check_pair(case,.35,.12))
            a,b,right_a,right_b = [r for r in pivot.summary(case) if r['window']=='compensated']
            self.assertEqual((a['frames'],a['toeXPeak'],a['toeXFrame'],a['firstNegativeFrame']),(1,8,hz+1,hz))
            self.assertEqual((b['frames'],b['toeXPeak'],b['toeXFrame']),(1,0,hz+1))
            self.assertIsNone(right_a['toeXPeak'])
            self.assertEqual(right_b['frames'],0)

    def test_wrong_input_correction_or_target(self):
        for name,value in [('phase',.2),('x',10),('hold',1),('offx',0),('aimy',1),('cx',-.05)]:
            case = pair(60)
            case['panels'][1][62]['legs'][0][name] = value
            with self.subTest(name=name),self.assertRaises(ValueError):
                pivot.check_pair(case,.35,.12)
        with self.assertRaisesRegex(ValueError,'wrong correction'):
            pivot.check_pair(pair(60),.35,.2)

    def test_direct_xy_in_stance(self):
        for hz in (60,90):
            rows = fixture(hz)
            rows[2*hz-2].update(cx=3,cy=4)
            rows[2*hz].update(cx=6,cy=8)
            a = decode(rows)
            rows[2*hz-2].update(aimx=3,aimy=4,ballx=3,bally=4)
            rows[2*hz].update(aimx=6,aimy=8,ballx=6,bally=8)
            b = decode(rows,1,True)
            with self.assertRaisesRegex(ValueError,'anchor drift'):
                decode(rows,1)
            case = dict(mode='VR',hz=hz,scenario='run',take=0,command=hz,panels=[a,b])
            self.assertTrue(pivot.check_pair(case,.35,.12,True))
            summary = list(pivot.summary(case,True))
            self.assertEqual([r['frames'] for r in summary if r['window']=='steady'],[hz]*4)
            self.assertEqual([r['heldPathXY'] for r in summary if r['window']=='before'],[0,5,0,0])
            self.assertEqual([r['heldFrames'] for r in summary if r['window']=='change'],[1]*4)
            self.assertEqual([r['heldPeakXY'] for r in summary if r['window']=='change'],[0,5,0,0])
            for key,wrong in [('aimy',0),('offx',.00001),('hold',0),('vx',10),('cx',1)]:
                row = b[hz-1]['legs'][0]
                with self.subTest(key=key),patch.dict(row,{key:wrong}),self.assertRaises(ValueError):
                    pivot.check_pair(case,.35,.12,True)

    def test_invalid_capture(self):
        rows = fixture(60)
        for name,value in [('phase',2),('side',0),('command',61),('input',0),('ballx','nan'),('rise',2),
                           ('alpha',.5),('desiredz',5),('previousz',2),('aimy',1),('frame',0),
                           ('reach',.991),('lift',1),('weight',.75)]:
            broken = rows.copy()
            broken[41] = dict(rows[41],**{name:value})
            with self.subTest(name=name),self.assertRaises(ValueError):
                decode(broken)
        for missing in (1,2):
            with self.assertRaisesRegex(ValueError,'incomplete panel'):
                decode(rows[:-missing])


if __name__=='__main__':
    unittest.main()
