"""Focused runner and cache checks. Only --live submits a new job to Unreal."""
import http.client
import gzip
import json
import math
from pathlib import Path
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

import full_capture as fc
import full_data
import full_library as lib
import full_server as server

LIVE = '--live' in sys.argv
if LIVE:
    sys.argv.remove('--live')
CASE = dict(mode='VR',speed=150,grade=35,terrain='slope',hz=90,clock='game',offset='-1,375')


class SmoothComparison(unittest.TestCase):
    def test_false_secondary_contact(self):
        samples = []
        for i in range(10):
            a,b = i/10,(i+1)/10
            row = dict(boxmode=2,pelvisadjust=0,prevphase=a,sync=b,markland=.15,marklift=.95,
                       land=i==1,rise=i==9,hold=1<=i<9,inputlift=6 if i==6 else 0,scale=1)
            samples.extend([row,row.copy()])
        with self.assertRaisesRegex(ValueError,'stance includes peak swing'):
            full_data.check_grade(samples,[],None,None,12,90)
        for r in samples:
            r.update(marklift=.45,rise=r['sync']==.5,hold=.15<=r['sync']<.45)
        full_data.check_grade(samples,[],None,None,12,90)

    def test_request(self):
        for clock,mask in [('clip',7<<10),('game',7<<13)]:
            for percent in (1,45):
                p = fc.parameters(dict(CASE,boxes=True,clock=clock,shorten=percent))
                parts = fc.request_row(p,mask).split(',')
                self.assertEqual((len(parts),parts[-3:]),(18,['-1.375',str(mask),str(percent)]))
                with self.assertRaises(ValueError):
                    fc.request_row(p,fc.box_mask(clock))
                with patch.object(lib,'fingerprint',return_value='new'), patch.object(lib,'catalog',return_value=[]), \
                        patch.object(lib,'capture') as submit, patch.object(lib,'publish',return_value=['new']):
                    self.assertEqual(lib.request(p,lambda s:None,lambda:False)[0],'new')
                    self.assertEqual(submit.call_args.args[0],[(p,mask)])
        for percent in (0,-1,46,5.5,True,'4',None):
            with self.subTest(percent=percent), self.assertRaises(ValueError):
                fc.parameters(dict(CASE,boxes=True,shorten=percent))
        with self.assertRaises(ValueError):
            fc.parameters(dict(CASE,shorten=10))
        with self.assertRaises(ValueError):
            fc.request_row(fc.parameters(dict(CASE,boxes=True)),7<<13)

    def test_schema(self):
        base = full_data.original(60)[0]+',used,direct,rebuilt,notifies,validcurve'
        for steady in (True,False):
            extra = ('sweepstate,sweepnz,sweepid,edgeid,surfacez' if steady else
                     'surface,surfacez,sweepid,floorid,reason,reference,annotation,grounded,sweepstate,sweepnz,edgeid')
            old = ','.join((base,extra,full_data.BOX_COLUMNS))
            new = old+',pelvisadjust,releasez,pelvisrequest,releasebase'
            full_data.check_schema(new,60,steady,True,True)
            for invalid in [old,new.replace(',releasez',''),new.replace(',releasez',',pelvisadjust')]:
                with self.assertRaises(ValueError):
                    full_data.check_schema(invalid,60,steady,True,True)
            with self.assertRaises(ValueError):
                full_data.check_schema(new,60,steady,True)

    def test_curve_keys_and_interpolation(self):
        for grade,value in [(0,1.),(15,.855),(22.5,.7475),(30,.64),(45,.49),(55,.49)]:
            full_data.check_stride_curve([dict(grade=grade,factor=value)],30)
        with self.assertRaises(ValueError):
            full_data.check_stride_curve([dict(grade=22.5,factor=.875*.85)],30)
        with self.assertRaises(ValueError):
            full_data.check_stride_curve([dict(grade=15,factor=.95)],30)

    def test_three_panels(self):
        def panel(factor=.95,stride=.95,x=0,grade=15,phase=.3,**delta):
            leg = dict(boxmode=2,pelvisadjust=0,grade=grade,factor=factor,stride=stride,
                       phase=phase,notifies=int(100*phase),ex=1)
            leg.update(delta)
            frame = dict(leg,x=x,y=0,base=0,cmps=150,legs=[leg,leg],sources=[dict(time=phase)])
            return dict(outcome='complete',block=None,frames=[frame])
        short = panel(.855,.855,phase=.4)
        full_data.compare([panel(),panel(),short])
        flat = panel(1.,1.,grade=0)
        full_data.compare([flat,flat,flat])
        for second,third in [(short,short),(panel(),panel(.855,.95)),(panel(),panel(.855,.855,x=1)),
                             (panel(),panel(.855,.855,grade=17)),(panel(),panel(.855,.95,grounded=1))]:
            with self.assertRaises(ValueError):
                full_data.compare([panel(),second,third])


class FinalZComparison(unittest.TestCase):
    def test_request(self):
        for clock,first in [('clip',16),('game',19)]:
            short = fc.parameters(dict(CASE,boxes=True,clock=clock,shorten=30))
            p = fc.parameters(dict(short,finalz=True))
            mask = 7<<first
            self.assertEqual(fc.box_modes(clock,30,True),tuple(range(first,first+3)))
            parts = fc.request_row(p,mask).split(',')
            self.assertEqual((len(parts),parts[-3:]),(18,['-1.375',str(mask),'30']))
            self.assertNotEqual(lib.base(short),lib.base(p))
            with self.assertRaises(ValueError):
                fc.request_row(p,fc.box_mask(clock,30))
            with self.assertRaises(ValueError):
                fc.request_row(short,mask)
            with patch.object(lib,'fingerprint',return_value='new'), patch.object(lib,'catalog',return_value=[]), \
                    patch.object(lib,'capture') as submit, patch.object(lib,'publish',return_value=['new']):
                self.assertEqual(lib.request(p,lambda s:None,lambda:False)[0],'new')
                self.assertEqual(submit.call_args.args[0],[(p,mask)])
        for invalid in [dict(finalz=True),dict(boxes=True,finalz=True),dict(shorten=30,finalz=True),
                        dict(boxes=True,shorten=30,finalz=False),dict(boxes=True,shorten=30,finalz=1)]:
            with self.subTest(params=invalid), self.assertRaises(ValueError):
                fc.parameters(dict(CASE,**invalid))

    def test_schema(self):
        base = full_data.original(90)[0]+',used,direct,rebuilt,notifies,validcurve'
        for steady in (True,False):
            extra = ('sweepstate,sweepnz,sweepid,edgeid,surfacez' if steady else
                     'surface,surfacez,sweepid,floorid,reason,reference,annotation,grounded,sweepstate,sweepnz,edgeid')
            old = ','.join((base,extra,full_data.BOX_COLUMNS,'pelvisadjust,releasez,pelvisrequest,releasebase'))
            new = old+',desiredz,previousz,filterz'
            full_data.check_schema(new,90,steady,True,True,True)
            lead = new+',leadangle,leadoffset'
            full_data.check_schema(lead,90,steady,True,True,True,True)
            full_data.check_schema(lead+',blendstride',90,steady,True,True,True,True,True)
            with self.assertRaises(ValueError):
                full_data.check_schema(lead,90,steady,True,True,True,True,True)
            with self.assertRaises(ValueError):
                full_data.check_schema(lead+',blendstride',90,steady,True,True,True,True)
            for invalid in [new,lead.replace(',leadangle',''),lead.replace(',leadoffset',',leadangle')]:
                with self.assertRaises(ValueError):
                    full_data.check_schema(invalid,90,steady,True,True,True,True)
            for invalid in [old,new.replace(',previousz',''),new.replace(',desiredz',',finalz')]:
                with self.assertRaises(ValueError):
                    full_data.check_schema(invalid,90,steady,True,True,True)
            with self.assertRaises(ValueError):
                full_data.check_schema(new,90,steady,True,True)

    def test_shared_short_stride(self):
        def panel(filterz=0,clock=.3,**delta):
            leg = dict(boxmode=2,pelvisadjust=.5,filterz=filterz,desiredz=5,aimz=5-filterz,
                       grade=15,factor=.855,stride=.855,phase=.3,annotation=0,inputlift=2.,hold=0)
            leg.update(delta)
            frame = dict(leg,x=0,y=0,base=0,cmps=150,legs=[leg,leg],sources=[dict(time=clock)])
            return dict(outcome='complete',block=None,frames=[frame])
        full_data.compare([panel(),panel(),panel(1)])
        for delta in [dict(clock=.31),dict(stride=.84),dict(phase=.4),dict(inputlift=3.),dict(hold=1),dict(annotation=2)]:
            with self.subTest(sample=delta), self.assertRaises(ValueError):
                full_data.compare([panel(),panel(),panel(1,**delta)])


class LeadComparison(unittest.TestCase):
    course = dict(terrain='course',mode='VR',speed=150,hz=90,clock='clip',offset='0',count=15,seed=1,
                  depth=[35,60],height=[10,27],gap=[45,120],tilt=[-12,12],boxes=True,finalz=True,
                  lead=True,baseline=30,shorten=40,rate=25,section=300,degrees=10)

    def test_request(self):
        p = fc.parameters(self.course)
        mask = 7<<22
        self.assertEqual(fc.box_modes('clip',40,True,True),(22,23,24))
        parts = fc.request_row(p,mask).split(',')
        self.assertEqual((len(parts),parts[3],parts[16:]),(22,'3',[str(mask),'40','25','300','30','10']))
        with patch.object(lib,'fingerprint',return_value='new'), patch.object(lib,'catalog',return_value=[]), \
                patch.object(lib,'capture') as submit, patch.object(lib,'publish',return_value=['new']):
            self.assertEqual(lib.request(p,lambda s:None,lambda:False)[0],'new')
            self.assertEqual(submit.call_args.args[0],[(p,mask)])
        with self.assertRaises(ValueError):
            fc.request_row(p,fc.box_mask('clip',40,True))
        for key in ('lead','boxes','finalz','rate','section','baseline','degrees'):
            with self.subTest(key=key),self.assertRaises(ValueError):
                fc.parameters({k:v for k,v in p.items() if k!=key})
        for change in (dict(clock='game'),dict(lead=1),dict(degrees=.99),dict(degrees=90.01),dict(degrees=True),
                       dict(rate=0),dict(rate=61),dict(rate=1.5),dict(section=99),dict(section=601),dict(baseline=46)):
            with self.subTest(change=change),self.assertRaises(ValueError):
                fc.parameters(dict(p,**change))
        for value in (1,7.5,90):
            q = fc.parameters(dict(p,degrees=value))
            self.assertNotEqual(lib.base(p),lib.base(q))
        plain = dict(CASE,clock='clip',boxes=True,shorten=40,finalz=True)
        q = fc.parameters(dict(plain,lead=True,baseline=1,rate=60,section=100,degrees=1))
        self.assertNotEqual(lib.base(plain),lib.base(q))

    def test_hill_geometry(self):
        p = dict(self.course,count=1)
        x,z = 750,0
        layout = [dict(x1=x,z1=z),dict(x0=400,x1=450,left=400,right=450,z0=12,z1=12,pitch=0)]
        for angle in [*range(5,46,5),0,*range(-45,0,5),0]:
            next_z = z+300*math.tan(math.radians(angle))
            layout.append(dict(x0=x,x1=x+300,z0=z,z1=next_z,pitch=angle))
            x,z = x+300,next_z
        layout[-1]['x1'] += 350
        full_data.check_layout(layout,p)
        for i,k in ((0,'x1'),(2,'z0'),(9,'pitch'),(11,'z1'),(-2,'x0'),(-1,'x1')):
            with self.subTest(i=i,k=k),self.assertRaises(ValueError):
                corrupted = [face.copy() for face in layout]
                corrupted[i][k] += .01
                full_data.check_layout(corrupted,p)

    def test_lead_shares_pose_and_tuning_shares_course(self):
        def panel(shift=0,time=.1,**changes):
            leg = dict(boxmode=2,pelvisadjust=0,filterz=1,leadangle=20,leadoffset=shift,used=.4+shift*.01,
                       grade=20,factor=.8,stride=.8,phase=.3,feetalpha=.15,grounded=1,hold=1,applied=1)
            leg.update(changes)
            sources = [dict(time=time,shiftedTime=time+shift*.01,shifted=leg['used'],refShifted=leg['used'])]
            f = dict(leg,x=1,y=0,base=0,cmps=150,legs=[leg,leg],sources=sources)
            return dict(outcome='complete',block=None,frames=[f])
        a,b = panel(),panel(-2)
        full_data.compare([a,b,panel(-2,feetalpha=.25)])
        for factor in (.7,.9):
            full_data.compare([a,b,panel(-3,.5,feetalpha=.25,hold=0,leadangle=30,applied=0,factor=factor,stride=factor)])
        for change in (dict(time=.2),dict(leadangle=19),dict(hold=0),dict(feetalpha=.25)):
            with self.subTest(change=change),self.assertRaises(ValueError):
                full_data.compare([a,panel(-2,**change),b])
        for change in (dict(grade=22),dict(grounded=0),dict(factor=.7,stride=.9),dict(factor=.7)):
            with self.subTest(change=change),self.assertRaises(ValueError):
                full_data.compare([a,b,panel(-2,**change)])


class StrideABComparison(unittest.TestCase):
    def test_request(self):
        hill = dict(LeadComparison.course,speed=300)
        p = fc.parameters(dict(hill,strideab=True))
        mask = 3<<25
        self.assertEqual(fc.box_modes('clip',40,True,True,True),(25,26))
        self.assertNotEqual(lib.base(p),lib.base(hill))
        parts = fc.request_row(p,mask).split(',')
        self.assertEqual((len(parts),parts[16:]),(22,[str(mask),'40','25','300','30','10']))
        with patch.object(lib,'fingerprint',return_value='new'), patch.object(lib,'catalog',return_value=[]), \
                patch.object(lib,'capture') as submit, patch.object(lib,'publish',return_value=['new']):
            self.assertEqual(lib.request(p,lambda s:None,lambda:False)[0],'new')
            self.assertEqual(submit.call_args.args[0],[(p,mask)])
        for invalid in (7<<22,1<<25,1<<26):
            with self.assertRaises(ValueError):
                fc.request_row(p,invalid)
        for change in (dict(strideab=1),dict(strideab=False),dict(clock='game'),dict(lead=False)):
            with self.assertRaises(ValueError):
                fc.parameters(dict(p,**change))
        with self.assertRaises(ValueError):
            fc.parameters(dict(CASE,boxes=True,clock='clip',shorten=40,finalz=True,strideab=True))

    def test_only_blend_changes(self):
        def panel(phase,**changes):
            leg = dict(boxmode=2,pelvisadjust=0,filterz=1,leadangle=phase*10,leadoffset=-phase,used=phase,
                       grade=20,factor=.8,stride=.8,strideoffset=-1.6,rate=1,run=1,phase=phase,feetalpha=.25,
                       grounded=1,viewsupport=10,hold=phase<.2,blendstride=phase,inputlift=phase*5,x=1,y=0,base=0,cmps=300)
            leg.update(changes)
            f = dict(leg,legs=[leg,leg],sources=[dict(time=phase)])
            return dict(outcome='complete',block=None,frames=[f])
        a,b = panel(.1),panel(.8)
        full_data.compare([a,b])
        for bad in ([a],[a,b,b],[a,dict(b,outcome='blocked')],[a,dict(b,block=[0,0])]):
            with self.assertRaises(ValueError):
                full_data.compare(bad)
        for key in ('x','y','base','cmps','grade','factor','stride','strideoffset','rate','run','feetalpha',
                    'grounded','viewsupport'):
            with self.subTest(key=key),self.assertRaises(ValueError):
                full_data.compare([a,panel(.8,**{key:99})])


class LockABComparison(unittest.TestCase):
    def test_request(self):
        p = fc.parameters(dict(LeadComparison.course,lockab=True))
        mask = 3<<27
        self.assertEqual(fc.box_modes(*fc.box_options(p)),(27,28))
        self.assertNotEqual(lib.base(p),lib.base(dict(LeadComparison.course,strideab=True)))
        self.assertEqual(fc.request_row(p,mask).split(',')[16:],[str(mask),'40','25','300','30','10'])
        with patch.object(lib,'fingerprint',return_value='new'), patch.object(lib,'catalog',return_value=[]), \
                patch.object(lib,'capture') as submit, patch.object(lib,'publish',return_value=['new']):
            self.assertEqual(lib.request(p,lambda s:None,lambda:False)[0],'new')
            self.assertEqual(submit.call_args.args[0],[(p,mask)])
        for invalid in (7<<22,3<<25,1<<27,1<<28):
            with self.assertRaises(ValueError):
                fc.request_row(p,invalid)
        for change in (dict(lockab=1),dict(lockab=False),dict(strideab=True),dict(clock='game'),dict(lead=False)):
            with self.subTest(change=change),self.assertRaises(ValueError):
                fc.parameters(dict(p,**change))
        with self.assertRaises(ValueError):
            fc.parameters(dict(CASE,boxes=True,clock='clip',shorten=40,finalz=True,lockab=True))

    def test_same_pose_different_box_hits(self):
        def panel(angle,time=.2,**changes):
            leg = dict(boxmode=2,pelvisadjust=0,filterz=1,leadangle=angle,leadoffset=-angle/10,used=angle/45,
                       grade=20,factor=.8,stride=.8,blendstride=.8,feetalpha=.25,viewsupport=10,phase=.3,
                       hold=1,rise=0,land=0,inputlift=.2,cx=2,cy=1,cz=5,hx=3,hy=0,boxx=angle,hit=angle!=0,anchored=angle!=0)
            leg.update(changes)
            sources = [dict(time=time,value=.5,shiftedTime=time-angle/300,shifted=leg['used'],refShifted=leg['used'])]
            frame = dict(leg,x=1,y=0,base=0,cmps=300,legs=[leg,leg],sources=sources)
            return dict(outcome='complete',block=None,frames=[frame])
        a = panel(20)
        for angle in (0,-5,20):
            full_data.compare([a,panel(angle)],lockab=True)
        full_data.compare([a,panel(0,cx=2.000004,hx=3.000004)],lockab=True)
        for cx,hx in ((2.000004,3),(2.00002,3.00002)):
            with self.assertRaises(ValueError):
                full_data.compare([a,panel(0,cx=cx,hx=hx)],lockab=True)
        for key in ('time','phase','hold','land','rise','stride','factor','blendstride','feetalpha','inputlift',
                    'viewsupport','cx','cy','cz'):
            with self.subTest(key=key),self.assertRaises(ValueError):
                full_data.compare([a,panel(0,**{key:99})],lockab=True)


class Runner(unittest.TestCase):
    def setUp(self):
        self.http = server.ThreadingHTTPServer(('127.0.0.1',0),server.Handler)
        self.http.bench = server.Bench()
        self.thread = threading.Thread(target=self.http.serve_forever,args=(.05,))
        self.thread.start()

    def tearDown(self):
        self.http.bench.cancel.set()
        self.http.shutdown()
        self.http.server_close()
        self.thread.join()

    def fetch(self,path='/api/state',p=None,code=200,**extra):
        con = http.client.HTTPConnection(*self.http.server_address,timeout=30)
        headers = {'Origin':f'http://127.0.0.1:{self.http.server_port}',
                   'X-Token':self.http.bench.token,'Content-Type':'application/json'}
        headers.update(extra)
        con.request('GET' if p is None else 'POST',path,None if p is None else json.dumps(p),headers)
        res = con.getresponse()
        data = json.loads(res.read())
        con.close()
        self.assertEqual(res.status,code,data if res.status!=200 else None)
        return data

    def wait(self):
        deadline = time.monotonic()+240
        while time.monotonic()<deadline:
            result = self.fetch()
            if not result['busy']:
                return result
            time.sleep(.25)
        self.fail('server timeout')

    def test_precision(self):
        for raw in ('-1,375','+20.6875','-.5','0','0.00000000000001','2.0000000000000004','1e100'):
            self.assertEqual(float(fc.parameters(dict(CASE,offset=raw))['offset']),float(raw.replace(',','.')))
        for raw in ('', '1e1000', 'NaN','inf', '3;quit','1.00000000000000000001','1,2.3',None,1.5):
            with self.assertRaises(ValueError):
                fc.parameters(dict(CASE,offset=raw))

    def test_local(self):
        self.fetch('/api/run',CASE,403,Origin='https://invalid.test')
        self.fetch('/api/run',CASE,403,**{'X-Token':'wrong'})
        self.fetch('/api/state',code=403,Host='invalid.test')
        self.fetch('/api/record/../request.csv',code=404)
        for option in ({'speed':True},{'grade':-44},{'command':'exit'},{'offset':'0'*4100},{'boxes':1},{'boxes':False}):
            self.fetch('/api/run',dict(CASE,**option),400)
        self.assertFalse(self.fetch()['busy'])

    def test_pivot_replay(self):
        with tempfile.TemporaryDirectory() as folder, patch.object(server,'PIVOT',Path(folder)/'pivot.html'), \
                patch.object(server,'LOCK_PIVOT',Path(folder)/'lock.html'):
            for key,source in (('pivot',server.PIVOT),('lockpivot',server.LOCK_PIVOT)):
                route = '/'+key
                self.assertFalse(self.fetch()[key])
                self.fetch(route,code=404)
                source.write_bytes(f'<title>{key}</title>'.encode())
                self.assertTrue(self.fetch()[key])
                self.fetch(route,code=403,Host='invalid.test')
                self.fetch(route+'/../Summary.csv',code=404)
                con = http.client.HTTPConnection(*self.http.server_address,timeout=10)
                con.request('GET',route)
                res = con.getresponse()
                self.assertEqual((res.status,res.read()),(200,source.read_bytes()))
                self.assertIn('text/html',res.getheader('Content-Type'))
                con.close()

    def test_preserve_trace_comparison(self):
        pair = dict(id='fixed',params=CASE,baseline='old')
        new = dict(id='new',params=CASE)
        with patch.object(server,'catalog',return_value=[new,pair,new]):
            current,archive = self.fetch()['records']
            self.assertIsNone(current['baseline'])
            self.assertEqual(archive,dict(pair,archived=True))
        with patch.object(server,'catalog',return_value=[pair,new]):
            self.assertEqual(self.fetch()['records'],[pair])

    def test_cancel_retry(self):
        wait = threading.Event()
        def fake(p,status,cancelled):
            wait.wait(5)
            if cancelled():
                raise ValueError('cancelled')
            return 'retried','done'
        with patch.object(server,'request',fake):
            self.fetch('/api/run',CASE)
            self.fetch('/api/run',CASE,409)
            self.fetch('/api/cancel',{})
            wait.set()
            result = self.wait()
            self.assertEqual((result['error'],result['result']),('cancelled',''))
            self.fetch('/api/run',CASE)
            self.assertEqual(self.wait()['result'],'retried')

    def test_integrity(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(lib,'CACHE',Path(temp)), patch.object(lib,'JOBS',Path(temp)):
            root = Path(temp)
            panel = gzip.compress(b'{"frames":[{"frame":0}]}')
            h = lib.store(panel,'.gz')
            p = fc.parameters(CASE)
            job = root / ('a'*32)
            (job/'report').mkdir(parents=True)
            files = {}
            for name in lib.DOCS+['0.csv','0.sources','0.ends']:
                (job/name).write_text('recorded')
                files[name] = fc.digest(job/name)
            manifest = dict(build='one',params=p,layout=[],panels=[h]*3,diverged=False,
                            index=0,job=job.name,files=files,controls=None)
            key = lib.store(fc.encode(manifest).encode(),'.json')
            self.assertEqual(b''.join(lib.replay_parts(key)),fc.encode(lib.replay(key)).encode())
            (root/'pending.part').write_text('crash')
            self.assertEqual(lib.reuse(p,'one')[0],key)
            for prop in (dict(clock='clip'),dict(offset='-1.3750000000000002')):
                self.assertEqual(lib.reuse(dict(p,**prop),'one')[1]['id'],key)
            for prop in (dict(mode='Flat'),dict(hz=60),dict(grade=30)):
                self.assertEqual(lib.reuse(dict(p,**prop),'one'),(None,None))
            self.assertEqual(lib.reuse(p,'two'),(None,None))
            box = dict(p,boxes=True)
            self.assertEqual(lib.reuse(box,'one'),(None,None))
            boxkey = lib.store(fc.encode(dict(manifest,params=box)).encode(),'.json')
            self.assertEqual(lib.reuse(box,'one'),(boxkey,None))
            for prop in (dict(clock='clip'),dict(offset='-1.3750000000000002')):
                self.assertEqual(lib.reuse(dict(box,**prop),'one'),(None,None))
            (root/(h+'.gz')).write_bytes(b'changed')
            with self.assertRaises(ValueError):
                lib.replay_parts(key)
            self.assertEqual(lib.reuse(p,'one'),(None,None))
            self.assertEqual(lib.store(panel,'.gz'),h)
            self.assertEqual(lib.reuse(p,'one')[0],key)
            newer = dict(p,offset='3.125')
            lib.store(fc.encode(dict(manifest,params=newer,controls=key)).encode(),'.json')
            self.assertEqual(lib.reuse(dict(newer,offset='4'),'one')[1]['id'],key)
            (job/'0.sources').write_text('changed')
            self.assertEqual(lib.reuse(newer,'one'),(None,None))
            with patch.object(lib,'fingerprint',return_value='one'):
                with self.assertRaises(ValueError):
                    lib.request(newer,lambda s:None,lambda:True)

    def test_child_stop(self):
        for cancel in (True,False):
            with self.subTest(cancel=cancel), tempfile.TemporaryDirectory() as temp, \
                    patch.object(fc,'JOBS',Path(temp)), patch.object(fc,'fingerprint',return_value='build'), \
                    patch.object(fc.subprocess,'Popen') as launch, patch.object(fc,'time') as timer:
                child = launch.return_value.__enter__.return_value
                child.poll.return_value = None
                timer.monotonic.side_effect = [0,400]
                checks = iter((False,cancel))
                with self.assertRaisesRegex(ValueError,'отменена' if cancel else 'Тайм-аут'):
                    fc.capture([(CASE,11)],lambda s:None,lambda:next(checks))
                child.kill.assert_called_once()
                child.wait.assert_called_once()
                self.assertFalse(list(Path(temp).glob('*/exit')))

    def test_changed_during_capture(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(fc,'JOBS',Path(temp)), \
                patch.object(fc,'fingerprint',side_effect=['one','two']), patch.object(fc.subprocess,'Popen') as launch, \
                patch.object(fc,'verify_job',return_value=dict(state='Success',warnings=0)):
            child = launch.return_value.__enter__.return_value
            child.poll.return_value = child.returncode = 0
            with self.assertRaisesRegex(ValueError,'изменились'):
                fc.capture([(CASE,11)],lambda s:None)
            child.kill.assert_not_called()
            request, = Path(temp).glob('*/request.json')
            self.assertEqual(json.loads(request.read_text())[0][0],fc.parameters(CASE))

    def test_bad_automation(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            (path/'editor.log').write_text('TEST COMPLETE. EXIT CODE: 0')
            (path/'exit').write_text('1')
            with self.assertRaises(ValueError):
                fc.verify_job(path)
            (path/'exit').write_text('0')
            (path/'report').mkdir()
            (path/'report/index.json').write_text(json.dumps({'tests':[
                dict(fullTestPath='VRShooter.Movement.BodyMesh.'+fc.TEST,state='Fail',errors=1)]}))
            with self.assertRaises(ValueError):
                fc.verify_job(path)

    def test_disagree(self):
        header = full_data.original(60)[0]+',used,direct,rebuilt,notifies,validcurve'
        header += ',surface,surfacez,sweepid,floorid,reason,reference,annotation,grounded,sweepstate,sweepnz,edgeid'
        full_data.check_schema(header,60,False)
        for field in ('sweepid','sweepstate','load','phase'):
            with self.assertRaises(ValueError):
                full_data.check_schema(header.replace(','+field+',',','),60,False)
        a = dict.fromkeys(full_data.SHARED,0)
        a['load'] = 0
        for field in ('socketz','viewz','eyex','balance','used'):
            with self.assertRaises(ValueError):
                full_data.check_pair(a,dict(a,**{field:999}))
        def sample(x,mark):
            leg = dict(land=mark)
            return dict(outcome='complete',frames=[dict(x=x,y=0,base=0,cmps=150,legs=[leg,leg],sources=[])])
        a,b = sample(0,0),sample(1,0)
        full_data.compare([a,b])
        self.assertEqual(b['outcome'],'diverged')
        with self.assertRaises(ValueError):
            full_data.compare([a,sample(0,1)])

    def test_box_request(self):
        for clock,mask,other in [('clip',112,896),('game',896,112)]:
            p = fc.parameters(dict(CASE,boxes=True,clock=clock))
            parts = fc.request_row(p,mask).split(',')
            self.assertEqual((len(parts),parts[-2:]),(17,['-1.375',str(mask)]))
            for wrong in (15,other,mask|other):
                with self.assertRaises(ValueError):
                    fc.request_row(p,wrong)
            with self.assertRaises(ValueError):
                fc.request_row(fc.parameters(CASE),mask)
            with patch.object(lib,'fingerprint',return_value='new'), patch.object(lib,'catalog',return_value=[]), \
                    patch.object(lib,'capture') as submit, patch.object(lib,'publish',return_value=['new']):
                self.assertEqual(lib.request(p,lambda s:None,lambda:False)[0],'new')
                self.assertEqual(submit.call_args.args[0],[(p,mask)])

    def test_box_schema(self):
        head = full_data.original(60)[0]+',used,direct,rebuilt,notifies,validcurve'
        for steady in (True,False):
            extra = ('sweepstate,sweepnz,sweepid,edgeid,surfacez' if steady else
                     'surface,surfacez,sweepid,floorid,reason,reference,annotation,grounded,sweepstate,sweepnz,edgeid')
            header = ','.join((head,extra,full_data.BOX_COLUMNS))
            full_data.check_schema(header,60,steady,True)
            for invalid in [header.replace(',boxmode,',','),header.replace(',finalqx,',',boxqx,')]:
                with self.assertRaises(ValueError):
                    full_data.check_schema(invalid,60,steady,True)
            with self.assertRaises(ValueError):
                full_data.check_schema(header,60,steady)

    def test_box_comparison(self):
        def panel(n,clock=.3,x=0,**delta):
            leg = dict(boxmode=n,used=.4,phase=.3,inputlift=2.,ex=1.,hit=n!=1,split=n==1,
                       continuous=n!=1,anchorz=n,targetz=n)
            leg.update(delta)
            f = dict(x=x,y=0,base=0,cmps=150,legs=[leg,leg],sources=[dict(shiftedTime=clock)])
            return dict(outcome='complete',block=None,frames=[f])
        full_data.compare([panel(0),panel(1),panel(2)])
        for delta in [dict(clock=.31),dict(used=.41),dict(phase=.4),dict(inputlift=3.),dict(ex=2.),dict(x=1)]:
            with self.assertRaises(ValueError):
                full_data.compare([panel(0),panel(1),panel(2,**delta)])

    @unittest.skipUnless(LIVE,'requires prepared controls and UE')
    def test_live(self):
        current = fc.fingerprint()
        control = next(m for m in lib.catalog() if lib.base(m['params'])==lib.base(CASE) and m['build']==current)
        for offset in ('-1,375','0'):
            p = dict(CASE,offset=offset)
            self.fetch('/api/run',p)
            out = self.wait()
            self.assertFalse(out['error'],out['error'])
            data = self.fetch('/api/record/'+out['result'])
            self.assertEqual(data['params'],fc.parameters(p))
            m = next(m for m in lib.catalog() if m['id']==out['result'])
            self.assertEqual(m['panels'][:2],control['panels'][:2])
            print(offset,m['id'],m['job'],out['status'],flush=True)
            if offset=='0':
                self.assertEqual(data['panels'][1],data['panels'][2])
            with patch.object(lib,'capture',side_effect=AssertionError):
                self.fetch('/api/run',p)
                self.assertEqual(self.wait()['result'],m['id'])

if __name__=='__main__':
    unittest.main()
