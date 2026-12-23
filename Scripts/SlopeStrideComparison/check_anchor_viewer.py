"""Inject assertions into a disposable offline copy and check it in headless Chromium."""
import csv
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from anchor_marks import OUT

CHECK = r"""
const msg=document.createElement('p');
msg.id='verdict';
let checks=0, count=0;
function ok(value,what){
  if(!value)throw Error(what+' '+id()+' frame '+frame);
  checks++;
}
try{
 const sample=__SOURCES__;
 const close=(x,y)=>Math.abs(x-y)<.00015;
 const panels=__PANELS__;
 if(panels===3){
   ok(id()==='Flat/150/-35/60'&&frame===28&&pair.length===3,'first view');
   ok(el(2,'.legs').textContent.includes('10,83')&&!$('#mix').hidden,'visible gap');
   ok($('#leftShare').textContent.includes('63,1')&&$('#solved').textContent.includes('22,84'),'equation');
 }else{
   ok(id()==='VR/300/35/90'&&frame===73&&pair.length===2,'first view');
   ok(el(0,'.legs').textContent.includes('12,08'),'visible gap');
 }
 const marked=[];
 const oldPath=path;
 path=(c,p,color,w,d)=>{
   if(p.length===5&&w===2&&p[0][0]===p[4][0])marked.push([p[1][0],p[0][1]]);
   oldPath(c,p,color,w,d)
 };
 for(const mode of ['VR','Flat'])for(const speed of [150,300])
 for(const grade of [-35,-30,-25,-15,0,15,25,30,35])for(const hz of [60,90]){
   Object.assign(state,{mode,speed,grade,hz});load();count++;
   ok(pair.length===panels&&$('.times').children.length,'paired');
   ok(pair.every((_,s)=>Math.abs(el(0,'.scene canvas').clientWidth-el(s,'.scene canvas').clientWidth)<=1),'scale');
   ok(document.documentElement.scrollWidth<=window.innerWidth,'viewport');
   for(const [s,t] of pair.entries()){
     ok(t.phase.length===4*hz&&t.legs.length===2&&el(s,'.legs').children.length===2,'poses');
     const [j,x,z,mx,mz,ox,oz,phase]=sample[id()][s];
     const l=t.legs[0];
     ok(close(l.ballx[j],x-ox)&&close(l.ballz[j],z-oz)&&close(t.phase[j],phase),'raw frame');
     ok(close(l.anchor[j],mx)&&close(l.az[j],mz-oz),'fixed marker');
     if(panels===3){
       const [pelvis,input,torso,weight,offset,shift]=sample[id()][s].slice(8);
       ok(close(t.real[j],pelvis-input)&&close(t.torso[j],torso),'final correction');
       if(s===2){
         ok(close(l.weight[j],weight*100)&&close(l.offset[j],offset)&&close(t.blend[j],shift),'weighted frame');
         ok(t.real.every((v,i)=>Math.abs(t.blend[i]-v)<.02),'final pelvis');
       }
     }
     const node=el(s,'.scene canvas'),w=node.clientWidth,h=node.clientHeight,k=Math.min(h/228,w/234);
     for(const i of [j,j+1]){
       marked.length=0;scene(s,t,i);
       ok(marked.some(([u,v])=>Math.abs(u-w/2-(mx-t.x[i])*k)<.01&&Math.abs(v-h*.69+(mz-t.floorz[i])*k)<.02),'moving origin');
     }
     for(const key of ['land','rise','place','release','knee','motion','drift','observed','bend','breaks','conflicts','bad',
                       ...(panels===3?['switch','drop','miss','recover','absent']:[])]){
       const opts=candidates(t,key);
       if(!opts.length)continue;
       const goal=opts.find(p=>p.v==null&&p.i>frame)??opts[0];
       jump(s,key);
       ok(frame===goal.i&&+$('#seek').value===goal.i,'jump '+key);
       if(key==='knee'||key==='drift'||key==='motion'){
         const values=key==='motion'?t.motion:t.legs.flatMap(l=>l[key]);
         ok(close(Math.max(...values),goal.v),'measured peak');
       }
     }
   }
   ok(pair[0].phase.every((v,i)=>pair.every(t=>v===t.phase[i])),'clock agreement');
   const seek=$('#seek');seek.value=25;seek.dispatchEvent(new Event('input'));
   $('#next').click();ok(frame===26,'forward');
   $('#back').click();ok(frame===25,'back');
   $('#speedup').value='.25';$('#play').click();ok(clock,'start');
   cancelAnimationFrame(clock);run(when+1000);ok(frame===25+Math.floor(hz*.25),'slow motion');
   $('#play').click();ok(!clock,'pause');
 }
 for(const opt of $('#metric').options){$('#metric').value=opt.value;plot()}
 for(const [key,e] of Object.entries(examples)){
   history.replaceState(null,'','#'+key);example();
   ok(pair.length&&(key==='mark'||frame===e[4]),'example '+key);
   if(key==='jerk')ok(!pair[0].suspended[324]&&pair[0].suspended[325]&&!pair[1].suspended[325],'guard');
   if(key==='down')ok(pair[0].legs[0].gap[331].toFixed(2)==='47.32','downhill');
   if(key==='drop')ok(pair[1].motion[28].toFixed(2)==='27.77','landing');
   if(key==='walk'&&panels===3)ok(pair[2].motion[56].toFixed(2)==='0.02','weighted release');
   if(key==='knee')ok(pair[2].legs[1].knee[83].toFixed(2)==='41.91','swing peak');
 }
 $('#frameDetails').open=true;readings();ok($('#live').children.length>=20,'evidence');
 const node=document.getElementById(id()),keep=node.textContent;
 node.textContent=JSON.stringify({error:'incomplete pair'});load();
 ok(!pair.length&&$('.transport').hidden&&el(0,'.unavailable').textContent.includes('incomplete pair'),'unavailable');
 node.textContent=keep;load();ok(pair.length===panels&&!$('.transport').hidden,'recovery');
 ok(!performance.getEntriesByType('resource').some(r=>!r.name.startsWith('file:')),'offline');
 msg.textContent='PASS '+count+' conditions '+panels+' panels '+checks+' assertions '+innerWidth+'px';
}catch(e){msg.textContent='FAIL '+e.message+' '+e.stack}
document.body.replaceChildren(msg);
"""


def raw_samples(folder, prefix, weighted):
    samples = {}
    fields = 'frame ballx ballz anchorx anchorz x plane phase'
    if weighted:
        fields += ' pelz inputpelvis appliedtorso weight offset shift'
    for hz in (60,90):
        with (folder / f'{prefix}{hz}.csv').open(encoding='utf-8-sig',newline='') as stream:
            last = None
            for r in csv.DictReader(stream):
                if r['side'] != '0':
                    continue
                mode, _, speed, grade, _, side = r['trial'].split('_')
                index = '/'.join([mode,speed,grade,str(hz)])
                if last and last['trial']==r['trial'] and last['anchored']==r['anchored']=='1':
                    samples.setdefault(index,{}).setdefault(side, [float(last[k]) for k in fields.split()])
                last = r
    return samples


def run(browser, folder=OUT, prefix='Final', weighted=False):
    page = (folder / 'compare.html').read_text(encoding='utf-8')
    panels = 3 if weighted else 2
    script = CHECK.replace('__SOURCES__',json.dumps(raw_samples(folder,prefix,weighted))).replace('__PANELS__',str(panels))
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        path = Path(tmp) / 'test.html'
        path.write_text(page.replace('</body>', '<script>'+script+'</script></body>'), encoding='utf-8')
        for width in (1440,390):
            args=[browser,'--headless=new','--disable-gpu','--disable-background-networking','--disable-extensions',
                  '--no-first-run','--disable-sync','--host-resolver-rules=MAP * ~NOTFOUND',
                  '--user-data-dir='+str(folder/'BrowserProfile'),f'--window-size={width},950','--dump-dom',path.as_uri()]
            result=subprocess.run(args,capture_output=True,timeout=120)
            dom=result.stdout.decode('utf-8','replace')
            verdict=dom.split('<p id="verdict">')[-1].split('</p>')[0][:400]
            print(verdict)
            if result.returncode or not verdict.startswith(f'PASS 72 conditions {panels} panels'):
                raise SystemExit(1)


if __name__ == '__main__':
    if len(sys.argv)>2:
        run(sys.argv[1],OUT.with_name('WeightedPelvis'),sys.argv[2],True)
    else:
        run(sys.argv[1])
