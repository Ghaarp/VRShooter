"""Focused regressions for the three measured solves and their classifications."""
import unittest
from copy import deepcopy
from unittest.mock import patch

import weighted as w


class Checks(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        wanted = ('Flat',150,-35)
        name = w.ik.label(wanted)
        cls.case = wanted
        cls.marks = w.ac.frozen(w.BASE)[name]
        cls.runs = {}
        for trial, modes in w.recordings(w.OUT,'Capture',60):
            if trial in (name,'Flat_0_150_0_0','VR_174_150_-35_0'):
                cls.runs[trial] = list(modes.values())
        cls.triple = cls.runs[name]
        cls.controls = next(list(v.values()) for k,v in w.ac.recordings(w.BASE,'Final',60) if k==name)

    def verify(self, rows):
        return w.validate(rows, self.controls, 60, self.case, self.marks)

    def test_bad_input_and_retry(self):
        for mode, key in ((0,'post'),(1,'targetx'),(2,'phase'),(2,'marklift'),(2,'aimz'),(2,'side')):
            bad = deepcopy(self.triple)
            bad[mode][3][key] += .001
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.verify(bad)
        for missing in (True,False):
            bad = deepcopy(self.triple)
            if missing:
                bad[2].pop()
            else:
                bad[2][4] = bad[2][2]
            with self.assertRaises(ValueError):
                self.verify(bad)
        self.verify(deepcopy(self.triple))

    def test_unclamped_difference(self):
        a,b,c = self.runs['Flat_0_150_0_0']
        i = next(i for i,r in enumerate(a) if r['load']>1)
        other = deepcopy(c)
        other[i]['load'] = 1.
        with self.assertRaisesRegex(ValueError,'load'):
            w.same(a,other,w.INPUT,'input')
        w.report.validate(other,60,'Flat',150,0,'A')
        self.assertEqual(other[i]['load'],1.)

    def test_failed_or_repeated_batch(self):
        with patch.object(w.ik,'check_result',side_effect=ValueError('failed capture')):
            with self.assertRaisesRegex(ValueError,'failed capture'):
                next(w.recordings(w.OUT,'Capture',60))
        pair = ('Flat_0_150_-35_0',{})
        with patch.object(w.ac,'recordings',return_value=[pair,pair]), patch.object(w,'recordings',return_value=[pair,pair]):
            with self.assertRaisesRegex(ValueError,'duplicate'):
                list(w.groups(w.OUT,'Capture',60,{pair[0]:self.marks}))

    def test_pose_faults_and_current_torso(self):
        _,b,c = deepcopy(self.runs['VR_174_150_-35_0'])
        i = 217
        self.assertAlmostEqual(b[2*i]['torso'],.00144,places=4)
        self.assertAlmostEqual(b[2*i]['appliedtorso'],21.487,places=2)
        self.assertEqual(w.check_pose(b,i,1,True),[[],[]])
        b[2*i]['appliedtorso'] = b[2*i]['torso']
        self.assertIn('torso',w.check_pose(b,i,1,True)[0])
        self.assertEqual(w.check_pose(c,i,2,True),[[],[]])
        for k,issue in [('shift','blend'),('weight','weight'),('ground','ground'),('pelz','pelvis')]:
            c[2*i][k] += .03
            self.assertIn(issue,w.check_pose(c,i,2,True)[0])
            c[2*i][k] -= .03

    def test_timing_and_transfers(self):
        self.assertEqual(w.reversals([dict(balance=x) for x in [0,-1,0,0,1,0,1,-1]]),[4,7])
        r = [dict(hold=x,land=i in (2,5,7),rise=i in (1,4,6)) for i,x in enumerate((1,0,1,1,0,1,0,1))]
        steps = list(w.stances(r,[0,0,0,0,0,1,0,0],[0]*8,60))
        self.assertEqual([s['complete'] for s in steps],[0,1,1,0])
        self.assertIsNone(steps[1]['firstTouch'])
        self.assertAlmostEqual(steps[1]['missingMs'],2000/60)
        self.assertEqual(steps[2]['firstTouch'],5)
        self.assertIsNone(steps[2]['firstHit'])

    def test_reach_priority_and_tolerance(self):
        a,b,c = deepcopy(self.triple)
        notes = []
        t = w.measure(c,self.case,60,a,2,[],notes)
        left = t['legs'][0]
        self.assertIn(28,left['events']['miss'])
        self.assertTrue(left['limited'][28])
        self.assertEqual(left['stats']['lostTargets'],0)
        self.assertGreater(left['stats']['missingMs'],0)
        self.assertAlmostEqual(t['stats']['descent'],max(r['freeshift']-r['pelz']+r['inputpelvis'] for r in c[::2]))
        self.assertFalse(left['events']['bad'])
        i = next(i for i in left['events']['recover'] if i>28)
        self.assertTrue(left['hitpoint'][i])
        self.assertFalse(left['limited'][i])
        self.assertGreater(t['stats']['motion'],t['stats']['motionLand'])
        self.assertFalse(t['drop'])
        self.assertIn(28,w.measure(b,self.case,60,a,1,[],[])['drop'])
        for delta in (.09999,.10001):
            r=c[2*i]
            r['ballz']=r['anchorz']+delta
            r['ballx'],r['bally']=r['anchorx'],r['anchory']
            notes=[]
            leg=w.measure(c,self.case,60,a,2,[],notes)['legs'][0]
            self.assertEqual(leg['touch'][i], delta < .1)
            self.assertEqual(i in leg['events']['bad'],delta > .1)
            self.assertEqual(any('reachable_miss' in row[7] for row in notes),delta > .1)

    def test_rise_and_swing_clearance(self):
        name='VR_174_150_35_0'
        a,b,_=next(list(v.values()) for k,v in w.recordings(w.OUT,'Capture',90) if k==name)
        t=w.measure(b,('VR',150,35),90,a,1,[],[])
        self.assertAlmostEqual(t['motion'][56],8.025,places=3)
        self.assertNotIn(56,t['drop'])
        r=b[2*56+1]
        self.assertFalse(r['anchored'])
        r['ballz']=w.ac.height(r,r['ballx'],r['bally'])-.11
        notes=[]
        w.measure(b,('VR',150,35),90,a,1,[],notes)
        self.assertTrue(any(row[6]==56 and 'clearance' in row[7] for row in notes))


if __name__ == '__main__':
    unittest.main()
