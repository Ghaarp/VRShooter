"""Focused regressions for phase extraction and the anchored slope report."""
import csv
import unittest
from copy import deepcopy
from unittest.mock import patch

import anchor_marks as marks
import anchors as ac


class AnnotationTests(unittest.TestCase):
    def test_independent_source(self):
        with (marks.OUT / 'marks.csv').open() as stream:
            rows = list(csv.reader(stream))
        self.assertEqual(len(rows), 36)
        self.assertEqual([list(map(str, r)) for r in marks.extract()], rows)

    def test_wrap_plateau_and_direct_exit(self):
        leg = [dict(sync=((94 + i) % 100)/100, inputlift=z) for i, z in
               enumerate([2, 1, 0, .5, .2, .4, .4, .7, 2, 1, 2])]
        land, rise = marks.events(leg, 1)
        self.assertAlmostEqual(land[0], .95)
        self.assertAlmostEqual(land[1], .03)
        self.assertAlmostEqual(rise[0], .005)
        self.assertAlmostEqual(rise[1], .035)
        self.assertAlmostEqual(marks.phase_median([.999, .01, .001]), .001)


class PairTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.name, trials = next(ac.recordings(marks.OUT, 'Final', 90))
        cls.control, cls.candidate = trials.values()
        cls.source = ac.controls(90)[cls.name]
        with (marks.OUT / 'marks.csv').open() as stream:
            cls.m = list(map(float, next(csv.reader(stream))[1:]))

    def verify(self, candidate, ref=None, control=None, timing=None):
        return ac.validate_pair(deepcopy(self.control if control is None else control), deepcopy(candidate),
                                90, ac.ik.CASES[0], self.source if ref is None else ref, timing or self.m)

    def test_bad_pair_and_retry(self):
        for key in ('frame','side','sync','cx','markland','previousbody','torso','normalz','hipy','reach','post'):
            bad = deepcopy(self.candidate)
            bad[8][key] += 1
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.verify(bad)
        with self.assertRaises(ValueError):
            self.verify(self.candidate[:-1])
        with self.assertRaises(ValueError):
            self.verify(self.candidate, ref=[])
        with self.assertRaises(ValueError):
            self.verify(self.candidate, timing=[1]*5)
        self.verify(self.candidate)

    def test_duplicate_and_failed_process(self):
        pair = {self.name+'_0':self.control, self.name+'_1':self.candidate}
        with patch.object(ac,'controls',return_value={self.name:self.source}):
            with patch.object(ac,'recordings',return_value=[(self.name,deepcopy(pair))]*2):
                result = ac.pairs(marks.OUT,'Final',90,{self.name:self.m})
                self.assertIn('duplicate',result[self.name]['error'])
            with patch.object(ac,'recordings',side_effect=ValueError('failed capture')):
                result = ac.pairs(marks.OUT,'Final',90,{self.name:self.m})
                self.assertTrue(all(r['error']=='failed capture' for r in result.values()))
            with patch.object(ac,'recordings',return_value=[(self.name,deepcopy(pair))]):
                self.assertIn('panels',ac.pairs(marks.OUT,'Final',90,{self.name:self.m})[self.name])

    def test_miss_does_not_change_phase(self):
        leg = deepcopy(self.candidate[::2])
        i = next(i for i, r in enumerate(leg) if i and r['hold'] and not r['land'])
        leg[i].update(hit=0., planted=0., continuous=0., applied=0.)
        ac.check_leg(leg,self.m[1:3])
        leg[i]['anchored'] = 0.
        with self.assertRaisesRegex(ValueError, 'anchor lifetime'):
            ac.check_leg(leg,self.m[1:3])

    def test_hold_and_valid_failure(self):
        a,b = self.verify(self.candidate)
        i = next(i for i,r in enumerate(b) if r['anchored'])
        b[i]['ballx'] += 1
        issues = []
        out = ac.measure(b,ac.ik.CASES[0],90,a,[],issues,1)
        self.assertIn(i//2,out['legs'][i%2]['events']['bad'])
        self.assertTrue(any('anchor' in v[6] for v in issues))
        self.assertNotIn('error',out)

    def test_limits(self):
        for scale in (.99999,1.,1.00001):
            a = ac.failures(.1*scale,-.1*scale,.1*scale,.01*scale,.02*scale,False)
            self.assertEqual(len(a),4 if scale>1 else 0)
        self.assertEqual(ac.failures(2.,2.,None,0.,0.,True),[])
        self.assertEqual(ac.failures(.101,0.,None,0.,0.,False),['anchor'])
        self.assertEqual(ac.failures(0.,-.101,None,0.,0.,False),['anchor'])

    def test_range_and_plane(self):
        r = dict(anchored=True,dx=0,dy=0,dz=0,hx=0,hy=0,hz0=100,upper=50,lower=50,
                 anchorx=0,anchory=0,anchorz=0,primary=1)
        self.assertEqual(ac.reach_range(r),(-100.,-1.))
        self.assertEqual(ac.ranges([r,r|dict(anchorz=99)]),(False,(-1.,-1.)))
        self.assertEqual(ac.ranges([r,r|dict(anchorz=100)]),(True,(-100.,-1.)))
        self.assertIsNone(ac.reach_range(r|dict(anchorx=100)))
        for sign in (-1,1):
            self.assertEqual(ac.height(dict(plane=12,x=5,y=2,normalx=-sign,normaly=0,normalz=1),10,2),12+sign*5)

    def test_events(self):
        # A partial start, a mark spanning phase zero and a final partial step.
        leg=[dict(sync=(.84+i*.05)%1,prevphase=(.79+i*.05)%1,inputlift=z,contact=z<=1,planted=True,
                  land=i in (4,9),rise=i==5,cx=i,cy=0)
             for i,z in enumerate([0,2,2,1,0,0,.4,2,2,1])]
        _,events,records=ac.match_events(leg)
        self.assertEqual(events['rise'],[6])
        self.assertIn(('land',3,4,1,1.,'matched'),records)
        self.assertIn(('rise',6,5,-1,None,'matched'),records)
        self.assertIn(('land',None,9,None,None,'partial'),records)
        leg[5]['rise']=False
        leg[6]['land']=True
        records=ac.match_events(leg)[2]
        self.assertIn(('rise',6,None,None,None,'missing'),records)
        self.assertIn(('land',None,6,None,None,'extra'),records)


if __name__ == '__main__':
    unittest.main()
