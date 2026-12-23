"""Targeted geometry, motion and evidence checks using the original weighted C control."""
import csv
import math
import unittest
from copy import deepcopy

import full_motion as m
import full_boxes as boxes


class BlendStride(unittest.TestCase):
    def test_idle_without_movement_player(self):
        frame = dict(phase=.2,stride=0,blendstride=-1,legs=[dict(blendstride=-1),dict(blendstride=-1)])
        with self.assertRaisesRegex(ValueError,'missing active Blend Space'):
            m.check_blend_stride([frame],filtered=True)
        frame['phase'] = -1
        m.check_blend_stride([frame],filtered=False)
        self.assertIsNone(frame['blendstride'])
        self.assertTrue(all(r['blendstride'] is None for r in frame['legs']))

    def test_only_saved_filter_can_lag(self):
        frame = dict(stride=.8,blendstride=.7,legs=[dict(blendstride=.7),dict(blendstride=.7)])
        m.check_blend_stride([frame],filtered=True)
        with self.assertRaisesRegex(ValueError,'unexpected Stride filtering'):
            m.check_blend_stride([frame],filtered=False)
        m.check_blend_stride([dict(frame,stride=.7)],filtered=False)
        frame['legs'][1]['blendstride'] = .8
        with self.assertRaisesRegex(ValueError,'inconsistent Blend Space'):
            m.check_blend_stride([frame],filtered=True)


class FinalFootprint(unittest.TestCase):
    floor = dict(x0=-50,x1=50,z0=0,z1=0)

    def test_partial_overlap_and_turn(self):
        layout = [self.floor,dict(x0=0,x1=10,z0=10,z1=10)]
        r = dict(finalx=-3,finaly=0,finalz=11,ex=1,ey=4,ez=1,finalqx=0,finalqy=0,finalqz=0,finalqw=1)
        self.assertEqual(boxes.clearance(r,boxes.axes(r,'final'),layout),(10,False))
        r.update(finalqz=math.sqrt(.5),finalqw=math.sqrt(.5))
        self.assertEqual(boxes.clearance(r,boxes.axes(r,'final'),layout),(0,True))
        r['finalz'] -= 3
        self.assertEqual(boxes.clearance(r,boxes.axes(r,'final'),layout),(-3,False))

    def test_pitch_and_sloping_edge(self):
        # A long box parallel to a 45 degree slope meets it along the lower edge.
        pitch = -math.pi/8
        r = dict(finalx=2,finaly=0,finalz=2+math.sqrt(2),ex=5,ey=2,ez=1,
                 finalqx=0,finalqy=math.sin(pitch),finalqz=0,finalqw=math.cos(pitch))
        layout = [dict(x0=1,x1=3,z0=1,z1=3)]
        gap,touch = boxes.clearance(r,boxes.axes(r,'final'),layout)
        self.assertTrue(touch)
        self.assertAlmostEqual(gap,0.)
        # Only the tilted end face can touch this box.
        for sign in (-1,1):
            block = dict(x0=0,x1=10,z0=1,z1=6,left=0,right=13) if sign>0 else dict(x0=-10,x1=0,z0=6,z1=1,left=-13,right=0)
            r.update(finalx=12*sign,finalz=5,ex=1,finalqy=0,finalqw=1)
            self.assertEqual(boxes.clearance(r,boxes.axes(r,'final'),[self.floor,block]),(0,False))

    def test_contact_threshold_and_width(self):
        layout = [dict(self.floor,y=0,extent=[50,5,1])]
        r = dict(finalx=0,finaly=3,ex=1,ey=2,ez=.1,finalqx=0,finalqy=0,finalqz=0,finalqw=1)
        basis = boxes.axes(r,'final')
        for gap in (-.1001,-.1,-.0999,.0999,.1,.1001):
            r['finalz'] = gap + r['ez']
            self.assertEqual(boxes.clearance(r,basis,layout)[1],abs(gap)<=.1)
        with self.assertRaises(ValueError):
            boxes.clearance(dict(r,finaly=3.1),basis,layout)

    def test_final_foot_separate_from_ball_and_input(self):
        r = dict(boxmode=2,grounded=1,sweeps=1,rays=0,ex=3,ey=2,ez=1,traceoffset=-1,
                 boxx=-10,boxy=0,boxz=1,boxqx=0,boxqy=0,boxqz=0,boxqw=1,
                 finalx=-2,finaly=0,finalz=5,finalqx=0,finalqy=0,finalqz=0,finalqw=1,footx=-2,footy=1,
                 ballx=-6,bally=0,ballz=4,body=2,inputlift=5,hold=0,anchored=0,applied=1,targetx=-10,targety=1,
                 hit=1,sweepstate=0,bottom=0,surfacez=0,sweepnz=1,nx=0,ny=0,nz=1)
        layout = [self.floor,dict(x0=0,x1=10,z0=6,z1=6)]
        m.contact(r,None,layout)
        boxes.measure(r,layout,True,0)
        self.assertEqual((r['penetration'],r['boxgap'],r['liftDeficit']),(0,-2,3))
        self.assertEqual(boxes.stats([r],[r]),dict(boxLost=1,boxPenetration=2,liftDeficit=3))
        for field in ('rays','sweeps','finalz','finaly','finalqw','ex','bottom','nz','boxx','boxy'):
            with self.subTest(field=field), self.assertRaises(ValueError):
                boxes.measure(dict(r,**{field:0 if r[field] else 1}),layout,True,0)
        # A miss still records the sweep endpoint, even when the solve falls back.
        miss = dict(r,applied=0,hold=1,sweepstate=1,hit=0,cx=-8,cy=2,dx=2,dy=1)
        boxes.measure(miss,layout,True,0,unlocked=True)
        with self.assertRaisesRegex(ValueError,'pose sweep'):
            boxes.measure(dict(miss,boxx=-9),layout,True,0,unlocked=True)

    def test_shifted_reference_and_edge(self):
        r = dict(boxmode=1,anchored=0,hold=0,hit=1,edgeid=-1,sweepstate=0,surface=1,sweepid=1,
                 surfacez=30,body=0,inputlift=20,aimz=50,plane=10)
        self.assertEqual(boxes.trial_ground(r,None,0),30)
        r['boxmode'] = 2
        with self.assertRaises(ValueError):
            boxes.trial_ground(r,None,0)
        r['aimz'] = 30
        self.assertEqual(boxes.trial_ground(r,None,0),30)
        r.update(aimz=35,body=15,hit=0,sweepstate=3,edgeid=1,surface=-1)
        self.assertEqual(boxes.trial_ground(r,None,0),10)
        self.assertEqual(boxes.trial_ground(r,dict(applied=1,ground=12),1),12)
        r.update(hold=1,aimx=2,aimy=5,landx=2,landy=5)
        self.assertEqual(boxes.trial_ground(r,None,0),10)
        with self.assertRaises(ValueError):
            boxes.trial_ground(dict(r,aimx=1),None,0)
        self.assertEqual(boxes.trial_ground(dict(r,aimx=1,cx=1,cy=5),None,0,unlocked=True),10)
        with self.assertRaises(ValueError):
            boxes.trial_ground(dict(r,cx=1,cy=5),None,0,unlocked=True)


class UnlockedStance(unittest.TestCase):
    def test_current_top_on_ramp_and_after_edge(self):
        old = dict(hold=1,rise=0,land=1,landx=1,landy=2,landz=3,cx=1,cy=2,cz=3,
                   anchored=1,anchorx=1,anchory=2,anchorz=3,surfacez=3,sweepstate=0,hit=1)
        current = dict(old,land=0,cx=2,cy=3,anchorx=2,anchory=3,anchorz=4,surfacez=4)
        m.check_stance(old,None,2,0,unlocked=True)
        m.check_stance(current,old,2,1,unlocked=True)
        with self.assertRaisesRegex(ValueError,'anchor XY'):
            m.check_stance(current,old,2,1)
        for key in ('anchorx','anchory','anchorz','anchored'):
            with self.subTest(key=key),self.assertRaises(ValueError):
                m.check_stance(dict(current,**{key:0}),old,2,1,unlocked=True)
        for state,grounded in ((3,1),(1,0)):
            missing = dict(current,anchored=0,hit=0,sweepstate=state,grounded=grounded)
            m.check_stance(missing,old,2,1,unlocked=True)
            m.check_stance(current,missing,2,2,unlocked=True)
            with self.assertRaisesRegex(ValueError,'current support'):
                m.check_stance(dict(missing,anchored=1),old,2,1,unlocked=True)

    def test_current_xy_during_stance(self):
        r = dict(hold=1,applied=1,cx=2,cy=3,aimx=1,aimy=3,filterz=1,feetalpha=.25,
                 previousz=8,request=4,desiredz=4,smooth=7,aimz=7)
        m.check_control(r,None,True,True,0)
        m.check_control(dict(r,aimx=2),None,True,True,0,unlocked=True)
        with self.assertRaisesRegex(ValueError,'direct XY'):
            m.check_control(r,None,True,True,0,unlocked=True)


class DynamicLead(unittest.TestCase):
    def test_signed_support_angle(self):
        p = dict(offset='0.5',degrees=10)
        rear = dict(cx=0,cy=2,hit=1,hold=0,impactx=0,impacty=2,impactz=0,nx=0,ny=0,nz=1)
        # A box can hit an adjacent face with the sole center already beyond the seam.
        front = dict(rear,cx=-5,hold=1,landx=20,landy=2,impactx=22,impactz=22,nx=-.5,nz=.5)
        def verify(a,b,angle,offset,lead=True,speed=150):
            f = dict(leadangle=angle,leadoffset=offset,cmps=speed)
            f['legs'] = [dict(l,**f) for l in (a,b)]
            m.check_lead(f,p,lead,1)
        verify(rear,front,45.,-4.)
        verify(front,rear,45.,-4.)
        verify(rear,dict(front,nx=.5,impactz=-22),-45.,5.)
        verify(rear,front,45.,.5,False)
        verify(rear,front,0.,.5,speed=0)
        verify(rear,dict(front,impactx=0),0.,.5)
        verify(dict(rear,hit=0),front,0.,.5)
        verify(rear,dict(front,impactz=-22,landx=0,nx=.5),-45.,5.)
        with self.assertRaisesRegex(ValueError,'wrong clip lead'):
            verify(rear,front,45.,5.)
        with self.assertRaisesRegex(ValueError,'wrong foot angle'):
            verify(rear,front,0.,.5)

    def test_main_contact_in_variable_cycle(self):
        heights = [2.,4.,.8,2.,.7,-1.,.4,.3,.7,2.,3.,.2]
        leg = [dict(reference=z,contact=z<=1.,scale=1.,sync=(i%9)/9,land=i in (4,11),rise=i==6)
               for i,z in enumerate(heights)]
        m.check_marks(leg,True)
        with self.assertRaisesRegex(ValueError,'landing marks'):
            m.check_marks(leg)
        leg[6]['rise'],leg[8]['rise'] = False,True
        with self.assertRaisesRegex(ValueError,'release marks'):
            m.check_marks(leg,True)


class FinalHeight(unittest.TestCase):
    def test_one_filter_across_contact_edge_and_fallback(self):
        previous = dict(aimz=8,ballz=7)
        for i,state in enumerate([dict(hold=1,land=1),dict(hold=1),dict(hold=0,rise=1),
                                  dict(hold=0,sweepstate=3),dict(hold=0,applied=0),dict(hold=0)]):
            target = 0 if i < 2 else 18
            z = previous['aimz']*.75 + target*.25
            r = dict(aimx=1,aimy=2,cx=1,cy=2,applied=1,feetalpha=.25,filterz=1,previousz=previous['aimz'],
                     request=target,desiredz=target,smooth=z,aimz=z,ballz=z+.5)
            r.update(state)
            m.check_control(r,previous,True,True,i)
            for change in (dict(aimz=target,smooth=target),dict(previousz=previous['ballz']),dict(filterz=0)):
                with self.subTest(frame=i,change=change), self.assertRaises(ValueError):
                    m.check_control(dict(r,**change),previous,True,True,i)
            previous = r

    def test_raw_xy_on_release_and_unfiltered_controls(self):
        old = dict(applied=1,ballx=12,bally=4,ballz=10,pelvisadjust=-4,aimz=11)
        r = dict(boxmode=2,applied=1,hold=0,anchored=0,rise=1,feetalpha=.25,body=25,inputlift=-2,
                 releasez=-15,releasebase=-4,aimx=14,aimy=6,cx=14,cy=6,hit=1,sweepstate=0,edgeid=-1,
                 surface=0,sweepid=0,surfacez=14,filterz=0,previousz=11,desiredz=14,aimz=14)
        m.check_release(r,old,True,1,direct_xy=True)
        m.check_control(r,old,True,False,1)
        for key in ('aimx','aimy','aimz'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                m.check_control(dict(r,**{key:r[key]-2}),old,True,False,1)
        filtered = dict(r,filterz=1,request=14,smooth=11.75,aimz=11.75)
        m.check_control(filtered,old,True,True,1)
        self.assertEqual(boxes.trial_ground(filtered,old,1),14)
        with self.assertRaisesRegex(ValueError,'box swing'):
            boxes.trial_ground(dict(filtered,desiredz=11.75),old,1)


class SmoothTransfer(unittest.TestCase):
    def test_release_from_solved_ball_and_clearance(self):
        prev = dict(applied=1,ballx=12,bally=4,ballz=10,pelvisadjust=-4)
        r = dict(boxmode=2,applied=1,hold=0,anchored=0,rise=1,feetalpha=.25,
                 body=25,inputlift=-2,releasez=-15,releasebase=-4,aimx=12,aimy=4,aimz=14,
                 hit=1,sweepstate=0,edgeid=-1,surface=0,sweepid=0,surfacez=14,pelvisadjust=-3)
        m.check_release(r,prev,True,1)
        self.assertEqual(boxes.trial_ground(r,prev,1),14)
        with self.assertRaisesRegex(ValueError,'box swing'):
            boxes.trial_ground(dict(r,aimz=10),prev,1)
        for key in ('aimx','aimy','releasez','releasebase'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                m.check_release(dict(r,**{key:r[key]+1}),prev,True,1)
        after = dict(r,rise=0,releasez=-11.25,releasebase=-3)
        m.check_release(after,r,True,2)
        for sample in (dict(after,hold=1),dict(after,applied=0),dict(after,releasez=-15)):
            with self.assertRaises(ValueError):
                m.check_release(sample,r,True,2)

    def test_weighted_reach_and_recovery(self):
        # A 100 cm leg, 99 cm reach and 109 cm hip height give a -10 cm upper bound.
        l = dict(anchored=1,weight=.25,upper=50,lower=50,hz0=109,
                 anchorx=0,anchory=0,anchorz=0,hx=0,hy=0,dx=0,dy=0,dz=0)
        r = dict(l,weight=.75,hz0=80)
        old = dict(pelvisadjust=0,pelvisrequest=0)
        f = dict(legs=[l,r],bodyalpha=.2,pelvisrequest=-5,pelvisadjust=-1)
        self.assertEqual(m.corrected_shift(f,old,0,1),-1)
        released = dict(f,legs=[dict(l,anchored=0),r],pelvisrequest=-4,pelvisadjust=-1.6)
        self.assertEqual(m.corrected_shift(released,f,0,2),-1.6)
        for key in ('pelvisadjust','pelvisrequest'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                m.corrected_shift(dict(released,**{key:0.}),f,0,2)


class FullMotion(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        wanted = {'Flat_0_150_-35_0_2': [], 'VR_174_150_-35_0_2': []}
        with (m.weighted.OUT / 'Capture60.csv').open(encoding='utf-8-sig', newline='') as stream:
            for row in csv.DictReader(stream):
                if row['trial'] in wanted:
                    r = {k:float(v) for k,v in row.items() if k != 'trial'}
                    r.update(used=r['balance'], surface=0, reason=0)
                    wanted[row['trial']].append(r)
        cls.reference = {name.split('_')[0]: [dict(legs=rows[i:i+2], **rows[i]) for i in range(0,len(rows),2)]
                         for name,rows in wanted.items()}
        angle = math.radians(-35)
        origin = 2000 + 12/math.cos(angle)
        cls.ramp = [dict(id=0,x0=-2000,x1=2000,z0=origin-2000*math.tan(angle),z1=origin+2000*math.tan(angle))]

    def run_case(self, mode='Flat', edit=None):
        rows = deepcopy(self.reference[mode])
        if edit:
            edit(rows)
        return rows, m.analyze(rows, self.ramp, dict(mode=mode,hz=60,terrain='slope'))

    def test_control_and_recovery(self):
        rows, stats = self.run_case()
        self.assertAlmostEqual(rows[28]['pelvisChange'], -2.05, places=2)
        self.assertFalse(rows[28]['legs'][0]['reachable'])
        self.assertTrue(rows[42]['legs'][0]['recovered'])
        self.assertEqual(stats['missedReachable'], 0)
        self.assertEqual(stats['active'], 240)
        self.assertGreater(stats['lost'], 0)
        self.assertLess(stats['shiftError'], .02)
        self.assertAlmostEqual(stats['kneeRate'], stats['knee']*60)

    def test_bad_evidence(self):
        for key in ('ground','prevground','offset','targetz','weight','shift','post','reach','viewsupport'):
            def change(rows):
                rows[42]['legs'][0][key] += .03
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.run_case(edit=change)
        with self.assertRaises(ValueError):
            self.run_case(edit=lambda frames:frames[2]['legs'][1].update(post=float('nan')))

    def test_camera_and_torso(self):
        rows, stats = self.run_case('VR')
        self.assertLess(stats['eye'], .02)
        self.assertLess(stats['torsoError'], .02)
        for key, issue in [('eyex','eye'),('socketz','eye'),('appliedtorso','torsoError')]:
            def change(rows):
                for record in [rows[9], *rows[9]['legs']]:
                    record[key] += .05
            with self.subTest(key=key):
                self.assertIn(issue, self.run_case('VR',change)[1]['issues'])

    def test_top_and_occluded_floor(self):
        floor = dict(x0=-5,x1=30,z0=0,z1=0)
        block = dict(x0=0,x1=10,z0=1,z1=6,left=0,right=13,y=0,extent=[6,10,3])
        self.assertEqual(m.surface([floor,block], 5,0), (3.5,3.5))
        self.assertEqual(m.surface([floor,block], 11,0), (None,4))
        self.assertEqual(m.surface([floor,block], 14,0), (0,0))
        self.assertEqual(m.surface([floor,block], 5,11), (0,0))
        self.assertEqual(m.surface([block], -1,0), (None,None))
        r = dict(ballx=11,bally=0,ballz=3,hold=False,anchored=False,inputlift=2)
        m.contact(r, None, [floor,block])
        self.assertFalse(r['touch'])
        self.assertEqual((r['penetration'],r['deficit']), (1,3))

    def test_ankle_corner_needs_verified_ground(self):
        layout = [dict(x0=-5,x1=30,z0=0,z1=0),dict(x0=0,x1=10,z0=1,z1=6,left=0,right=13)]
        r = dict(aimx=-1,aimy=0,surface=0,surfacez=0,sweepid=1,hit=0,sweepstate=3,
                 sweepnz=.16,edgeid=-1,hold=True,anchored=True)
        m.check_trace(r,layout,1)
        self.assertEqual(m.trial_ground(r,None,layout,1),0)
        for change in (dict(sweepstate=101),dict(sweepnz=5),dict(sweepid=24),dict(edgeid=91)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                m.check_trace(dict(r,applied=False,**change),layout,1)
        for change in (dict(sweepstate=1),dict(sweepstate=2),dict(sweepstate=4),dict(sweepstate=5),
                       dict(sweepid=-1),dict(surface=-1),dict(surface=1),dict(surfacez=5),dict(hit=1)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                m.check_trace(dict(r,**change),layout,1)
                m.trial_ground(dict(r,**change),None,layout,1)
        r.update(aimx=11,surface=-1,surfacez=4,edgeid=1,hold=False,anchored=False)
        old = dict(applied=True,ground=2.)
        self.assertEqual(m.trial_ground(r,old,layout,1),2.)
        for change in (dict(edgeid=0),dict(anchored=True),dict(hold=True),dict(surface=0),dict(surfacez=6)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                m.trial_ground(dict(r,**change),old,layout,1)
        with self.assertRaises(ValueError):
            m.trial_ground(r,dict(old,applied=False),layout,1)

    def test_floor_and_point_differ(self):
        low = dict(x0=-2,x1=0,z0=0,z1=0)
        high = dict(x0=0,x1=2,z0=15,z1=15)
        r = dict(ballx=.01,bally=0,ballz=0,hold=True,anchored=True,anchorx=-.01,anchory=0,anchorz=0,
                 hx=0,hy=0,hz0=90,hipz=90,dx=0,dy=0,dz=0,upper=50,lower=50,land=False)
        m.contact(r, None, [low,high])
        self.assertTrue(r['hitpoint'])
        self.assertFalse(r['touch'])
        self.assertEqual(r['penetration'],15)
        r.update(ballx=-.11001)
        m.contact(r, None, [low,high])
        self.assertTrue(r['touch'])
        self.assertFalse(r['hitpoint'])
        for z, ok in [(.09999,True), (.1,True), (.10001,False)]:
            r.update(ballx=-.01,ballz=z)
            m.contact(r, None, [low,high])
            self.assertEqual((r['touch'],r['hitpoint']), (ok,ok))

    def test_transfers_and_terrain_jump(self):
        frames = [dict(pelz=z,plane=ground,appliedtorso=0,used=balance,legs=[dict(post=knee,land=0,rise=0)])
                  for z,ground,balance,knee in [(100,0,1,1),(95,0,0,2),(95,20,-1,4),(89,20,-1,16)]]
        stats = {}
        m.motion(frames, True, 60, stats)
        self.assertEqual((stats['drops'],stats['ground'],stats['pelvis']), (1,20,6))
        self.assertEqual((stats['knee'],stats['kneeTransfer'],stats['kneeTransferFrame']), (12,2,2))
        self.assertFalse(frames[1]['drop'])
        self.assertFalse(frames[2]['drop'])
        self.assertTrue(frames[3]['drop'])

    def test_dynamic_marks_across_clipped_contact(self):
        leg = [dict(reference=z,scale=1,contact=z<=1,land=i in (3,8),rise=i in (1,5))
               for i,z in enumerate([0,.4,2,.8,0,.2,.6,3,.5])]
        m.check_marks(leg)
        for i,k in ((3,'land'),(5,'rise'),(6,'contact')):
            changed = deepcopy(leg)
            changed[i][k] = not changed[i][k]
            with self.subTest(key=k), self.assertRaises(ValueError):
                m.check_marks(changed)

    def test_dynamic_fallback_preserves_view_filter(self):
        old = dict(viewsupport=10.,base=10.)
        sample = dict.fromkeys(m.ik.SHARED, 0)
        sample.update(applied=0,reason=6,used=-.3,controlshift=0.,shift=0.,eyedelta=0.,appliedtorso=0.,
                      floorid=1,grounded=1,plane=30.,base=30.,bodyalpha=.25,viewsupport=15.,pelz=90.,inputpelvis=90.)
        for travel in (0.,20.):
            sample.update(grounded=int(not travel),reason=3 if travel else 6,viewsupport=15+travel*.75)
            frame = dict(sample,legs=[sample,sample])
            m.check_body(frame,old,True,False,1)
            sample['viewsupport'] += .03
            with self.assertRaisesRegex(ValueError,'view filter'):
                m.check_body(dict(sample,legs=[sample,sample]),old,True,False,1)


if __name__ == '__main__':
    unittest.main()
