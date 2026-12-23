"""Check a published pivot replay in an isolated headless Chrome profile."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile


CHECK = r"""
<script>
(async()=>{
 const result=document.createElement('p');
 result.id='verdict';
 let checks=0, error;
 window.addEventListener('error',e=>error=e.message);
 function ok(value,label){
  if(error||!value)throw new Error(error||label);
  checks++;
 }
 function pick(key,value){
  $(key).value=value;
  $(key).dispatchEvent(new Event('change'));
 }
 function fitPage(){
  ok(document.documentElement.scrollWidth<=innerWidth,'page overflow');
  for(const node of document.querySelectorAll('article,canvas')){
   ok(node.clientHeight>0&&node.clientWidth>0&&node.scrollWidth<=node.clientWidth+1,'clipping '+node.tagName);
  }
 }
 try{
  const lock=typeof unlocked!=='undefined'&&unlocked;
  ok(record.mode==='VR'&&record.scenario==='run'&&record.hz===Math.max(...data.map(t=>t.hz)),'default replay');
  ok(panels.length===2&&$('panels').children.length===2,'pair');
  ok($('course').hidden&&$('course').getAttribute('href')===(lock?'/#lock':'/#stride'),'offline link');
  if(lock){
   ok(!$('lockHelp').hidden&&$('releaseHelp').hidden&&panels[1].rows[4].textContent.includes('Сдвиг в опоре'),'mode description');
   ok([...document.querySelectorAll('h2')].map(e=>e.textContent).join('/')==='A · С фиксацией XY/B · Без фиксации XY','panel labels');
  }
  const starts=[];
  for(const r of data.filter(t=>t.mode==='VR'&&t.scenario==='run'&&t.hz===record.hz)){
   const [a,b]=r.panels;
   for(let i=r.command;i<=r.command+.7*r.hz;i++)for(let n=0;n<2;n++){
    const foot=b[i].legs[n];
    if(foot.rise&&(lock||Math.abs(foot.offx)>1e-6))starts.push(Math.abs(a[i].legs[n].ballx-a[i-1].legs[n].ballx));
   }
  }
  if(starts.length)ok(index===featured.i&&featured.distance===Math.max(...starts),'largest scored release');
  fitPage();
  for(const r of data){
   for(const key of ['scenario','hz','mode','take'])pick(key,r[key]);
   ok(record===r,'selected record');
   ok($('take').hidden===(r.scenario!=='run'),'run takes');
   const [a,b]=r.panels;
   $('command').click();
   ok(index===r.command&&a[index].input!==a[index-1].input,'command');
   $('pelvisPeak').click();
   const steps=a.slice(r.command).map((f,i)=>Math.abs(f.pelz-a[r.command+i-1].pelz));
   ok(steps[index-r.command]===Math.max(...steps),'pelvis shortcut');
   ok(panels[0].rows[7].cells[1].textContent===signed(a[index].aimx-a[index].cx),'anchor distance');
   if(['run','walk'].includes(r.scenario)){
    $('turn').click();
    ok(index>=r.command&&a[index].vx<0&&a[index-1].vx>=0,'actual reversal');
    if(lock){
     ok(!$('steady').hidden,'reverse shortcut visible');
     $('steady').click();
     ok(index===a.length-r.hz&&a[index].vx<0,'steady reverse shortcut');
     const held=b.findIndex((f,i)=>i>r.command&&f.legs.some((l,n)=>l.hold&&b[i-1].legs[n].hold));
     if(held>=0){
      seek(held);
      for(let s=0;s<2;s++)for(let n=0;n<2;n++){
       const [p,q]=[r.panels[s][held-1].legs[n],r.panels[s][held].legs[n]];
       const step=p.hold&&q.hold?fmt(Math.hypot(q.ballx-p.ballx,q.bally-p.bally)):'—';
       ok(panels[s].rows[4].cells[n+1].textContent===step,'motion during contact');
       if(s===1)ok(Math.abs(q.cx-q.aimx)<1e-4&&Math.abs(q.cy-q.aimy)<1e-4,'unlocked target');
      }
     }
    }
   }
   else if(lock)ok($('steady').hidden,'no reverse shortcut');
   if(!$('release').hidden){
    $('release').click();
    ok(b[index].legs.some(l=>l.rise),'release shortcut');
    const atRelease=index;
    for(let s=0;s<2;s++)for(let n=0;n<2;n++){
     const row=r.panels[s][index].legs[n];
     const cells=panels[s].rows;
     if(!lock)ok(cells[4].cells[n+1].textContent===signed(row.offx),'offset');
     if(index)ok(cells[3].cells[n+1].textContent===signed(row.ballx-r.panels[s][index-1].legs[n].ballx),'toe delta');
    }
    if(!$('next').disabled){
     $('next').click();ok(index>atRelease&&b[index].legs.some(l=>l.rise),'next release');
     $('prev').click();ok(index===atRelease,'previous release');
    }
   }
   fitPage();
  }
  if(lock&&data.some(t=>t.hz===90)){
   for(const [button,i] of [['exampleBody',126],['exampleFoot',232]]){
    $(button).click();
    ok(index===i&&record.mode==='VR'&&record.hz===90&&record.take===0&&record.scenario==='run','first take '+i);
    ok($('focusHint').textContent&&!$('examples').hidden,'example hint');
    fitPage();
   }
  }
  const target=data.find(t=>t.scenario==='run'&&t.take===2&&t.mode==='Flat');
  history.replaceState(null,'','#run/2/'+target.hz+'/Flat/42');
  navigate();
  ok(index===42&&record===target,'deep link');
  $('step').click();ok(index===43,'step');
  $('back').click();ok(index===42,'back');
  $('seek').value=0;
  $('seek').dispatchEvent(new Event('input'));
  ok(index===0&&$('back').disabled&&panels.every(p=>p.rows[3].cells[1].textContent==='—'),'first frame');
  $('at').value=9999;$('at').dispatchEvent(new Event('change'));
  ok(index===record.panels[0].length-1&&$('step').disabled,'last frame');
  for(const id of ['trail','ghost','zoom'])$(id).click();
  for(const key of ['ballx','cx','aimx','pre','post','pelz']){
   pick('metric',key);
   for(const side of ['both','0','1']){
    pick('side',side);
    for(const s of [0,1]){
     $(s?'peakB':'peakA').click();
     const frames=record.panels[s];
     const values=frames.slice(record.command).map((f,i)=>{
      const prev=frames[i+record.command-1];
      return Math.max(...(side==='both'?[0,1]:[+side]).map(n=>Math.abs(f.legs[n][key]-prev.legs[n][key])));
     });
     ok(values[index-record.command]===Math.max(...values),'peak '+key);
    }
   }
  }
  fitPage();
  $('command').click();
  $('speed').value='.5';$('play').click();
  ok(playing,'play');
  cancelAnimationFrame(animation);
  tick(start+200);
  ok(index===record.command+Math.floor(.1*record.hz),'speed');
  $('play').click();
  await new Promise(done=>setTimeout(done,150));
  ok(!playing&&location.hash.endsWith('/'+index),'pause and link');
  result.textContent='PASS '+data.length+' pairs '+checks+' assertions '+innerWidth+'px';
 }catch(e){result.textContent='FAIL '+e.message+' '+e.stack}
 document.body.replaceChildren(result);
})()
</script>
"""


def run(browser, path):
    source = Path(path).read_text(encoding='utf-8')
    if source.count('</body>') != 1 or '__PIVOT_DATA__' in source:
        raise ValueError('Expected generated pivot HTML with embedded recordings')
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        page = root / 'pivot.html'
        page.write_text(source.replace('</body>', CHECK + '</body>'), encoding='utf-8')
        for width in (1440, 520):
            args = [browser, '--headless=new', '--disable-gpu', '--disable-background-networking',
                    '--disable-extensions', '--no-first-run', '--disable-sync', '--user-data-dir=' + str(root / 'profile'),
                    f'--window-size={width},950', '--virtual-time-budget=2500', '--dump-dom', page.as_uri()]
            test = subprocess.run(args, capture_output=True, timeout=120)
            verdict = re.search(r'<p id="verdict">([^<]+)</p>', test.stdout.decode('utf-8', 'replace'))
            message = verdict[1][:500] if verdict else 'Missing verdict'
            print(message, flush=True)
            if test.returncode or not message.startswith('PASS '):
                raise SystemExit(1)


if __name__ == '__main__':
    run(*sys.argv[1:])
