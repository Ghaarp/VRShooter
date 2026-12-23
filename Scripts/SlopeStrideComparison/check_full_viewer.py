"""Test the UI with synthetic data or pass --records for measured replay and a real cache hit."""
import csv
import json
import subprocess
import sys
import tempfile
import threading
from unittest.mock import patch

from full_capture import HERE, OUT
from full_server import Handler, Bench, ThreadingHTTPServer

CHECK = r"""
(async()=>{
 const verdict=document.createElement('p');verdict.id='verdict';
 let checks=0;
 function ok(v,label){
   if(!v)throw Error(label+' '+$('message').textContent);
   checks++;
 }
 try{
   const samples=__SAMPLES__,live=!!samples;
   const slopes=[];
   for(const mode of ['Flat','VR'])for(const speed of [150,300])
   for(const grade of [-35,-30,-25,-15,0,15,25,30,35])for(const hz of [60,90])
     slopes.push({mode,speed,grade,hz,terrain:'slope',clock:'clip',offset:'1.25'});
   const stairs={...slopes[0],terrain:'stairs',count:3,depth:[30,30],height:[15,15],down:false};
   delete stairs.grade;
   const blocks={...stairs,terrain:'blocks',gap:[50,60],tilt:[-5,10],seed:1295};
   delete blocks.down;
   const list=[...slopes,stairs,blocks].map((params,i)=>({id:String(i),params}));
   const walk={boxes:true,mode:'VR',speed:150,hz:90,terrain:'blocks',count:30,seed:1,depth:[35,60],
               height:[10,27],gap:[45,120],tilt:[-12,12],offset:'-3.5',clock:'game'};
   const reach={boxes:true,shorten:30,mode:'VR',speed:150,hz:90,terrain:'slope',grade:35,offset:'-3.5',clock:'clip'};
   const z={...walk,count:6,clock:'clip',offset:'0',shorten:30,finalz:true};
   const hill={...z,terrain:'course',count:15,lead:true,baseline:30,shorten:40,rate:25,section:300,degrees:10};
   const stride={...hill,strideab:true,speed:300},strideWalk={...stride,speed:150};
   const locked={...hill,lockab:true,speed:300},lockedWalk={...hill,lockab:true};
   const mock=(p,n)=>({
     params:p,layout:[{id:0,x0:-1200,x1:50,z0:0,z1:0},{id:1,x0:50,x1:1400,z0:15,z1:15,extent:[10,20,20]}],
     panels:(p.strideab||p.lockab?[0,1]:[0,1,2]).map(s=>({outcome:n?'blocked':'complete',frames:Array.from({length:n||(p.strideab?3200:p.lockab?4500:4*p.hz)},(_,i)=>({
       x:i,base:i>=50?15:0,pelx:i,pelz:90,inputpelvis:90,used:Math.sin(i*.05),balance:0,applied:i!==50,
       sources:[{clip:'AS.Test',player:123,curve:'FootSupportBalance',w:1,time:.5,shiftedTime:.6,hz:30,delta:.01}],
       reason:i===50?6:0,transfer:i===50,pelvisChange:1,
       legs:[0,1].map(j=>({hipx:i,hipz:90,kneex:i+10,kneez:48,footx:i,footz:7,ballx:i+5,ballz:0,
          anchorx:53,anchorz:15,anchored:true,aimx:53,aimz:15,cx:i,cz:2,post:i%22,offset:3,gap:0,touch:true,hold:true,hitpoint:i!==40}))
     }))}))
   });
   const fake=async key=>{
     if(key==='state')return {token:'test',records:list,lockpivot:list.some(r=>r.params.lockab),pivot:true};
     const params=list.find(r=>r.id===key.split('/')[1]).params;
     if(!params.boxes)return mock(params);
     const data=mock(params,params.shorten?0:params.speed===150?2100:300);
     if(params.terrain==='course'){
       const first=100+60*params.count;
       data.layout=[{id:0,x0:-40,x1:first,z0:0,z1:0}];
       for(let id=1;id<=params.count;id++){
         const x0=60*id;
         data.layout.push({id,x0,x1:x0+40,left:x0,right:x0+40,z0:15,z1:15,extent:[20,20,7.5]});
       }
       let z0=0;
       for(let k=0;k<20;k++){
         const x0=first+k*params.section,pitch=k<9?5*(k+1):k===9?0:5*(k-19);
         const z1=z0+params.section*Math.tan(pitch*Math.PI/180);
         data.layout.push({id:data.layout.length,x0,x1:x0+params.section,z0,z1,pitch});
         z0=z1;
       }
     }
     for(const [s,panel] of data.panels.entries()){
       panel.stats={boxLost:1,boxPenetration:4,liftDeficit:0,issues:['boxPenetration']};
       if(params.shorten)panel.frames.forEach((f,i)=>{
         const short=params.finalz||s===2;
         f.stride=short ? .62 : .75;
         f.phase=(i/(short?60:75))%1;
         f.sources[0].player=short?456:123;
         f.pelvisadjust=s?-3.25:0;
         if(params.finalz)f.legs.forEach((l,n)=>Object.assign(l,{
           desiredz:0,previousz:6,feetalpha:1/6,filterz:s===2?1:0,aimz:s===2?5:0,
           land:n===1&&i===253,weight:n ? .73 : .27
         }));
         if(params.lead){
           const pair=params.strideab||params.lockab;
           f.x=pair?i*params.speed/params.hz:20*i;
           if(pair)f.blendstride=s||params.lockab?f.stride:f.stride-.06;
           f.leadangle=data.layout.findLast(a=>a.x0<=f.x).pitch||0;
           f.leadoffset=+params.offset-(s||pair?f.leadangle/params.degrees:0);
           f.legs.forEach(l=>Object.assign(l,{filterz:1,feetalpha:(s===2||pair?params.rate:15)/params.hz,
             leadangle:f.leadangle,leadoffset:f.leadoffset}));
           if(params.lockab)f.legs.forEach(l=>Object.assign(l,{
             hold:i%10<7,anchored:i%10<7&&i!==2,land:i%10===0,ballx:s?i:.5,bally:s?i*2:0
           }));
         }
       });
       panel.frames.forEach(({legs},i)=>legs.forEach(l=>Object.assign(l,{
         boxx:i,boxz:6,boxqx:0,boxqy:0,boxqz:Math.SQRT1_2,boxqw:Math.SQRT1_2,
         finalx:i+5,finalz:15,finalqx:0,finalqy:.5,finalqz:0,finalqw:Math.sqrt(.75),
         ex:5,ey:14,ez:6,impactx:i-1,impactz:0,nx:0,nz:1,sweeps:1,rays:s||params.shorten?0:1,sweepstate:0,releasez:s?-2.25:0,
         boxgap:i===51?-4:0,boxtouch:i!==51,liftDeficit:null
       })));
     }
     return data;
   };
   if(!live){
     api=fake;
     await refresh(true);
     ok(frame===28&&$('boxKeys').hidden&&$('boxExamples').hidden,'startup with old records');
     for(const params of [walk,{...walk,count:6,speed:300,offset:'3.0'}])list.push({id:String(list.length),params});
     await refresh(true);
     ok(frame===944&&!$('boxKeys').hidden&&$('shorten').disabled,'startup with box records');
     list.push({id:'c'.repeat(64),params:reach});
     await refresh(true);
     ok(frame===94&&$('zExample').hidden&&same(request(),reach),'startup with reach records');
     list.unshift({id:'b'.repeat(64),params:{...reach,finalz:true}},{id:'a'.repeat(64),params:z});
     await refresh(true);
     ok(frame===253&&same(request(),z)&&$('hillExample').hidden,'startup with filtered Z records');
     list.unshift({id:'d'.repeat(64),params:hill});
     await refresh(true);
     ok(frame===0&&same(request(),hill)&&!hasExample('stride'),'startup with hill records');
     list.unshift({id:'e'.repeat(64),params:stride},{id:'f'.repeat(64),params:strideWalk});
     await refresh(true);
     ok(frame===1592&&$('lockPivotReplay').hidden&&!$('pivotReplay').hidden&&!hasExample('lock'),'old stride startup');
     list.unshift({id:'1'.repeat(64),params:locked},{id:'2'.repeat(64),params:lockedWalk});
   }
   await refresh(true);
   ok(record&&frame===0&&location.hash==='#lock'&&same(request(),locked)&&$('variant').value==='lock','lock startup');
   ok(hasExample('lock')&&hasExample('lockWalk')&&!$('lockPivotReplay').hidden&&!$('pivotReplay').hidden,'lock shortcuts');
   ok($('lockPivotReplay').getAttribute('href')==='/lockpivot#run/0/90/VR/126','lock reversal link');
   if(live){
     const initial=$('records').value;
     await $('request').onsubmit(new Event('submit'));
     while($('fields').disabled)await new Promise(done=>setTimeout(done,150));
     while(!record&&!$('message').classList.contains('warn'))await new Promise(done=>setTimeout(done,150));
     ok(record&&$('records').value===initial&&!$('recording').hidden,'cached lock browser POST');
   }
   for(const [key,params] of [['lock',locked],['lockWalk',lockedWalk]]){
     if(key==='lockWalk'){history.replaceState(null,'','#'+key);await linkedRecord()}
     ok(frame===0&&same(request(),params)&&!request().strideab,'lock parameters '+key);
     ok(panels.length===2&&panels.map(el=>el('h2 b').textContent).join('/')==='A · С фиксацией/B · Без фиксации','lock titles');
     ok(!$('lockHelp').hidden&&!$('lockHint').hidden&&$('strideHint').hidden&&$('leadHint').hidden,'lock hints');
     ok(document.documentElement.scrollWidth<=innerWidth&&$('factors').textContent.includes('обеих панелей'),'lock viewport');
     ok($('route').querySelector('select').length===16&&$('route').querySelectorAll('button').length===21,'lock sections');
     if(!live){
       const [a,b]=record.panels.map(p=>p.frames);
       ok(a[1].legs[0].drift===0&&b[1].legs[0].drift===Math.hypot(1,2),'horizontal toe distance');
       ok(b[2].legs[0].drift===null&&b[3].legs[0].drift===0&&b[7].legs[0].drift===null,'contact loss and swing');
       ok(b[50].legs[0].drift===null&&b[51].legs[0].drift===0,'fallback reset');
     }
     for(const [s,panel] of record.panels.entries()){
       $('panel').selectedIndex=s;$('panel').dispatchEvent(new Event('change'));
       $('event').value='drift';jump(true);
       const f=panel.frames[frame],el=panels[s];
       const peak=Math.max(...panel.frames.flatMap(t=>t.legs.map(l=>l.drift??-1)));
       ok(f.legs.some(l=>l.drift===peak)&&panel.stats.drift===peak,'stance peak '+s);
       ok($('summary').rows[0].cells[s+1].textContent===fmt(peak),'drift summary '+s);
       ok(!el('.drift').hidden&&el('.drift .l').textContent===fmt(f.legs[0].drift)&&el('.drift .r').textContent===fmt(f.legs[1].drift),'drift display '+s);
       ok(Math.abs(f.legs[0].feetalpha*params.hz-params.rate)<1e-5&&el('.blend b').textContent===fmt(f.blendstride,4),'lock settings '+s);
     }
   }
   history.replaceState(null,'','#stride');await linkedRecord();
   ok($('lockHint').hidden&&$('lockHelp').hidden&&panels.every(el=>el('.drift').hidden)&&$('event').value!=='drift','hide lock data');
   ok(record&&frame===1592&&same(request(),stride)&&$('variant').value==='stride','stride startup');
   ok(hasExample('stride')&&hasExample('strideWalk')&&hasExample('hill'),'stride shortcuts');
   ok(!$('strideHelp').hidden&&!$('strideHint').hidden&&$('leadHelp').hidden&&$('leadHint').hidden,'stride hints');
   ok($('factors').textContent.includes('обеих панелей')&&document.documentElement.scrollWidth<=innerWidth,'stride viewport');
   ok(panels.length===2&&$('panels').children.length===2&&$('values').children.length===2&&$('panel').length===2,'two panels and graph');
   ok($('panel').selectedIndex===1&&panels.map(el=>el('h2 b').textContent).join('/')==='Было/Без фильтра Stride','stride labels');
   ok($('comparison').querySelectorAll('th').length===4&&$('summary').rows[0].cells.length===4,'two panel summary');
   $('measurements').open=true;render(frame);
   ok($('measurements').querySelectorAll('th').length===5&&$('numbers').rows[0].cells.length===5,'two panel measurements');
   for(const [s,panel] of record.panels.entries()){
     const f=panel.frames[frame],el=panels[s],l=f.legs[0];
     ok(Number.isFinite(f.blendstride)&&el('.blend b').textContent===fmt(f.blendstride,4)&&el('.timing b').textContent===fmt(f.stride,4),'measured stride pair '+s);
     ok(Math.abs(l.feetalpha*stride.hz-stride.rate)<1e-5&&Math.abs(f.leadoffset+f.leadangle/stride.degrees)<1e-6,'shared Z and lead '+s);
     $('panel').selectedIndex=s;$('panel').dispatchEvent(new Event('change'));
     ok($('sample').textContent.includes(labels[s])&&$('eventInfo').textContent.includes(labels[s]),'stride panel selection '+s);
   }
   $('measurements').open=false;
   $('back').click();ok(frame===1591,'stride previous frame');
   $('next').click();ok(frame===1592,'stride next frame');
   $('route').querySelector('button').click();
   ok(frame===0&&panels.every(el=>el('.dx .l').textContent==='—'),'stride first frame');
   for(const [key,params,i,side] of [['strideWalk',strideWalk,3058,1],['stride',stride,1592,0]]){
     history.replaceState(null,'','#'+key);await linkedRecord();
     ok(record&&frame===i&&same(request(),params),'stride shortcut '+key);
     const title=$(key+'Example').textContent;
     ok(title.includes(side?'правая стопа':'левая стопа')&&title.includes((i-1)+' → '+i),'stride shortcut caption '+key);
     for(const [s,panel] of record.panels.entries()){
       const l=panel.frames[i].legs[side],prev=panel.frames[i-1].legs[side];
       ok(panels[s](side?'.dx .r':'.dx .l').textContent===signed(l.aimx-prev.aimx)+' / '+signed(l.ballx-prev.ballx),'world X delta '+key+' '+s);
     }
   }
   $('shorten').value=35;$('shorten').dispatchEvent(new Event('input',{bubbles:true}));
   ok(!record&&same(request(),{...stride,shorten:35}),'shared stride control');
   history.replaceState(null,'','#hill');await linkedRecord();
   ok(panels.length===3&&$('panel').length===3&&$('values').children.length===3&&$('strideHint').hidden,'restore three panels');
   ok(record&&frame===0&&same(request(),hill)&&!$('recording').hidden&&hasExample('hill'),'course startup');
   ok(!$('leadHelp').hidden&&!$('leadHint').hidden&&$('zHint').hidden&&$('clockField').hidden,'lead hints');
   ok(document.documentElement.scrollWidth<=innerWidth&&!$('route').hidden,'course viewport');
   ok(panels.every(el=>!el('.lead').hidden&&!el('.height').hidden),'lead panels');
   const jumpBlock=$('route').querySelector('select'),buttons=[...$('route').querySelectorAll('button')];
   ok(jumpBlock.options.length===16&&buttons.length===21,'all course sections');
   jumpBlock.selectedIndex=15;jumpBlock.dispatchEvent(new Event('change'));
   ok(frame===+jumpBlock.value&&jumpBlock.hasAttribute('aria-current'),'block shortcut');
   const reference=record.panels[0].frames;
   for(const [k,btn] of buttons.entries()){
     btn.click();
     const face=record.layout[k+15],i=k?reference.findIndex(f=>f.x>=face.x0):0;
     ok(frame===i&&btn.hasAttribute('aria-current')&&!jumpBlock.value,'course section '+k);
     if(k&&face.pitch)ok(btn.textContent===signed(face.pitch,0)+'°','section label '+k);
   }
   $('panel').selectedIndex=2;
   $('measurements').open=true;buttons[7].click();
   for(const [s,panel] of record.panels.entries()){
     const f=panel.frames[frame],el=panels[s];
     ok(el('.lead').textContent.includes(signed(f.leadangle,1)+'°')&&el('.lead').textContent.includes(signed(f.leadoffset)+' кадр.'),'measured lead '+s);
     ok(Math.abs(f.leadoffset-(s?-f.leadangle/hill.degrees:0))<1e-6,'signed clip offset '+s);
     ok($('numbers').rows[1].cells[2*s+1].textContent===signed(f.leadoffset,3),'offset details '+s);
     ok(Math.abs(f.legs[0].feetalpha*hill.hz-(s===2?25:15))<1e-5,'filter rate '+s);
   }
   const active=record.panels[2].frames[frame];
   active.sources.forEach((src,i)=>{
     if(src.curve)ok($('sources').rows[i].cells[7].textContent===signed(1000*(active.leadoffset*(Math.sign(src.delta)/src.hz))),'source shift');
   });
   $('measurements').open=false;
   seek(last());ok(buttons.at(-1).hasAttribute('aria-current'),'exit current section');
   if(!live){
     history.replaceState(null,'','#hill');await linkedRecord();
     ok(frame===0&&same(request(),hill),'course shortcut');
     const link='#record/'+hillRecord().id+'/200';
     history.replaceState(null,'',link);await linkedRecord();
     ok(frame===200&&$('route').querySelector('[aria-current]').textContent==='-45°','link to descent');
     for(const [id,bad] of [['filterRate',['',0,1.5,61]],['degrees',['',.9,91]]]){
       const base=$(id).value;
       for(const value of bad){
         $(id).value=value;let error=false;
         try{request()}catch{error=true}
         ok(error,'invalid '+id+' '+value);
       }
       $(id).value=base;
     }
     history.replaceState(null,'',location.pathname);
     $('variant').value='z';$('variant').dispatchEvent(new Event('input',{bubbles:true}));
     ok(!record&&same(request(),{...z,count:15})&&$('hillOption').disabled&&!$('clockField').hidden,'switch out of course');
   }
   if(!live)ok($('revision').hidden,'no archive toggle without matching pair');
   history.replaceState(null,'','#z');await linkedRecord();
   ok(frame===253&&hasExample('z')&&same(request(),z)&&$('variant').value==='z','z shortcut');
   ok($('route').hidden&&$('leadHint').hidden&&panels.every(el=>el('.lead').hidden),'no course controls on z');
   ok(!$('zHint').hidden&&!$('zHelp').hidden&&$('syncHint').hidden&&$('reachHelp').hidden,'z hints');
   ok(!$('shorten').disabled&&$('factors').textContent.includes('всех панелей'),'shared stride');
   ok(document.documentElement.scrollWidth<=innerWidth,'z viewport');
   ok(panels.map(el=>el('h2 b').textContent).join('/')==='Было/Прямые XY/Фильтр Z','z titles');
   ok($('comparison').textContent.includes('Фильтр Z − Прямые XY'),'z summary');
   $('measurements').open=true;render(frame);
   const before=record.panels[0].frames[frame];
   for(const [s,panel] of record.panels.entries()){
     const f=panel.frames[frame],l=f.legs[1],el=panels[s];
     ok(f.stride===before.stride&&f.phase===before.phase,'same motion '+s);
     ok(l.land&&el('.right').textContent.includes(pct(l.weight)),'right foot landing weight '+s);
     ok(!!l.filterz===(s===2)&&!el('.height').hidden&&el('.height .r').textContent===fmt(l.desiredz)+' → '+fmt(l.aimz),'z values '+s);
     const expected=[fmt(l.desiredz),fmt(l.previousz),s===2?pct(l.feetalpha):'Без фильтра',fmt(l.aimz),fmt(l.ballz)];
     ok(expected.every((v,i)=>$('numbers').rows[i].cells[2*s+2].textContent===v),'z measurements '+s);
     ok(el('tbody tr:nth-child(2) td:last-child').textContent.includes(signed(l.post-panel.frames[frame-1].legs[1].post,1)+'°'),'knee delta '+s);
   }
   $('measurements').open=false;
   history.replaceState(null,'',location.pathname);
   if(reachRecord()){
     await example('reach');
     ok(frame===94&&$('zHint').hidden&&$('zHelp').hidden&&panels.every(el=>el('.height').hidden),'reach example after z');
     ok(same(reach,request())&&!$('shorten').disabled&&!$('syncHint').hidden,'reach startup');
     ok(document.documentElement.scrollWidth<=innerWidth,'reach viewport');
     ok($('factors').textContent.includes('15° × 0,900')&&$('factors').textContent.includes('45° × 0,700'),'extra multipliers');
     ok(panels.map(el=>el('h2 b').textContent).join('/')==='Box Max/Коррекция/Короткий шаг','reach titles');
     ok($('summary').textContent.includes('Максимальный просвет под боксом'),'stance box gap');
     if(live){
       const frames=record.panels[0].frames;
       const maxGap=Math.max(...frames.flatMap(f=>f.legs.filter(l=>l.hold).map(l=>l.boxgap)));
       ok(maxGap===record.panels[0].stats.maxBoxGap&&frames[events[0].boxGap[0]].legs.some(l=>l.hold&&l.boxgap===maxGap),'stance peak frame');
     }
     const link='#record/'+reachRecord().id+'/';
     history.replaceState(null,'',link+'32');
     await refresh(true);
     ok(record&&frame===32&&same(request(),reach),'deep link to frame');
     ok(panels.every((el,s)=>el('.timing').textContent.includes(fmt(record.panels[s].frames[frame].stride,4))),'measured stride');
     ok(panels.every((el,s)=>el('.timing').textContent.includes(pct(record.panels[s].frames[frame].phase))),'measured phase');
     ok(record.panels[0].frames.some((f,i)=>f.stride!==record.panels[2].frames[i].stride),'different slope stride');
     for(const s of [0,2]){
       $('panel').selectedIndex=s;$('panel').dispatchEvent(new Event('change'));
       const f=record.panels[s].frames[frame];
       ok($('sample').textContent.includes(labels[s])&&$('sample').textContent.includes(fmt(f.stride,4)),'selected stride');
       ok($('sources').rows.length===f.sources.length&&(!f.sources.length||$('sources').textContent.includes(f.sources[0].player)),'selected sources');
     }
     if(!live){
       $('measurements').open=true;render(32);
       ok($('numbers').textContent.includes('-3,25')&&$('numbers').textContent.includes('-2,25'),'reach adjustments');
       $('measurements').open=false;
       history.replaceState(null,'',link+'360');await linkedRecord();
       ok(!record&&$('message').classList.contains('warn'),'out-of-range link');
       history.replaceState(null,'','#reach');await linkedRecord();
       ok(record&&same(request(),reach),'named example');
     }
     history.replaceState(null,'',location.pathname);
     for(const value of ['','0','1.5','46']){
       $('shorten').value=value;let error=false;
       try{request()}catch{error=true}
       ok(error,'invalid shortening '+value);
     }
     for(const value of [1,45]){
       $('shorten').value=value;$('shorten').dispatchEvent(new Event('input',{bubbles:true}));
       ok(!record&&same(request(),{...reach,shorten:value}),'shortening boundary '+value);
     }
   }
   if(traceRecord(true)){
     await example('box944');
     ok(same(walk,request())&&!$('boxKeys').hidden&&$('revision').hidden,'box form');
     ok(document.documentElement.scrollWidth<=innerWidth,'box viewport');
     ok(panels.map(el=>el('h2 b').textContent).join('/')==='C++/Box/Box Max','box labels');
     ok($('summary').textContent.includes('Проникновение бокса')&&$('comparison').textContent.includes('Box Max − Box'),'box stats');
     $('measurements').open=true;seek(944);
     const counts=Array.from($('numbers').rows[0].cells).slice(1).map(c=>c.textContent);
     ok(counts.join(',')==='1 / 1,1 / 1,1 / 0,1 / 0,1 / 0,1 / 0','query counts');
     for(const i of [324,944,1080,1144,1378,2059,287]){
       const key='box'+i;
       if(live&&!hasExample(key))continue;
       ok(hasExample(key),'shortcut available '+key);
       await example(key);ok(frame===i&&request().speed===(i===287?300:150),'shortcut '+key);
       if(live&&i===2059)ok(record.panels.slice(1).every(p=>p.frames.slice(i,2100).every(f=>f.legs[0].hold&&!f.legs[0].anchored&&f.legs[0].edgeid>=0)),'pending at edge');
     }
     if(!live){
       const l=record.panels[0].frames[0].legs[0];
       for(const [key,expected] of [['box',14],['final',5*.5+6*Math.sqrt(.75)]]){
         const x=outline(l,key,(x,z)=>[x,z]).map(p=>p[0]-l[key+'x']);
         ok(Math.abs(Math.max(...x)-expected)<1e-6&&Math.abs(Math.min(...x)+expected)<1e-6,'rotated extent '+key);
       }
       const draw=path,marks=[];
       path=(c,p,color,w,d)=>{
         if(p.length===7&&w===1.45)marks.push('sweepBox');
         if(p.length===7&&w===2.4)marks.push('finalBox');
         if(p.length===5&&color==='white'&&p[0][0]===p[1][0]&&p[1][1]<p[0][1])marks.push('normal');
         draw(c,p,color,w,d);
       };
       l.sweepstate=1;render(0);
       ok(marks.filter(k=>k==='sweepBox').length===5&&marks.filter(k=>k==='normal').length===5,'no impact on miss');
       marks.length=0;
       render(1);
       for(const id of ['sweepBox','finalBox','normal']){
         ok(marks.filter(k=>k===id).length===6,'overlay '+id);
         marks.length=0;$(id).click();ok(!marks.includes(id),'hide '+id);
       }
       path=draw;
       for(const id of ['sweepBox','finalBox','normal'])$(id).click();
       $('event').value='boxDepth';jump(true);
       ok(frame===51&&panels[2]('td:nth-child(2)').textContent==='-4,00','penetration event');
       ok(events[0].boxLoss[0]===51,'box support lost');
       Object.assign(l,{sweepstate:3,edgeid:1,anchored:false});render(0);
       ok(panels[0]('.badge').textContent.includes('нет опоры'),'unplanted edge during stance');
     }
     $('zoom').click();
     ok(frame===+$('seek').value&&panels.every(el=>Math.abs(el('canvas').clientWidth-panels[0]('canvas').clientWidth)<=1),'zoom');
     $('zoom').click();$('measurements').open=false;
     if(live)for(const [name,i] of [['upBox',325],['downBox',238]]){
       if(!hasExample(name))continue;
       await example(name);ok(frame===i&&record.params.boxes&&record.params.terrain==='slope','slope '+name);
       ok(record.panels.every(t=>t.frames[i].legs.every(l=>l.sweeps===1&&l.rays===0)),'one sweep on the slope');
     }
   }
   for(const p of slopes){
     const key=[p.mode,p.speed,p.grade,p.hz].join('/');
     const r=records.find(({params:q})=>!q.boxes&&q.terrain==='slope'&&q.mode===p.mode&&q.speed===p.speed&&q.grade===p.grade&&q.hz===p.hz);
     ok(r,'record '+key);
     await openRecord(r);
     ok(record&&last()===4*p.hz-1&&record.panels.length===3,'length '+key);
     ok(same(request(),r.params),'form '+key);
     ok($('boxKeys').hidden&&panels[0]('h2 b').textContent==='C'&&!request().boxes,'legacy labels');
     ok(document.documentElement.scrollWidth<=innerWidth,'viewport');
     ok(panels.every(el=>Math.abs(el('canvas').clientWidth-panels[0]('canvas').clientWidth)<=1),'scale');
     if(live){
       const [i,x,z,b,a]=samples[key];render(i);
       const f=record.panels[0].frames[i];
       ok(Math.abs(f.legs[0].ballx-x)<.00015&&Math.abs(f.legs[0].ballz-z)<.00015,'raw pose '+key);
       ok(Math.abs(f.balance-b)<.00001&&Math.abs(f.legs[0].anchorx-a)<.00015,'raw input '+key);
       ok($('values').firstChild.textContent.includes(signed(Math.max(-1,Math.min(1,f.used)),4)),'displayed balance');
       ok($('sources').rows.length===f.sources.length,'sources');
       ok(!$('comparison').hidden&&$('summary').rows.length>15,'comparison stats');
     }
     $('seek').value=26;$('seek').dispatchEvent(new Event('input'));
     $('back').click();ok(frame===25,'back');$('next').click();ok(frame===26,'next');
     $('play').click();cancelAnimationFrame(clock);run(when+1000);
     ok(frame===26+Math.floor(p.hz*.25),'clock');$('play').click();ok(!clock,'pause');
     for(let s=0;s<3;s++){
       $('panel').selectedIndex=s;
       for(const [k,v] of Object.entries(events[s])){
         if(!v.length)continue;
         const next=v.find(i=>i>frame)??v[0];
         $('event').value=k;jump(true);ok(frame===next,'jump '+k);
       }
     }
   }
   for(const [key,ex] of Object.entries(examples)){
     await example(key);
     ok(frame===(ex[4]??events[0].peak[0]),'shortcut '+key);
   }
   if(live&&traceRecord()){
     await example('trace');
     const revision=$('revision');
     ok(frame===1144&&!revision.hidden&&record.panels[2].frames[frame].applied,'trace shortcut');
     revision.selectedIndex=1;await revision.onchange();
     ok(frame===1144&&record.panels[2].frames[frame].reason===4,'original rejection');
     seek(1146);
     revision.selectedIndex=0;await revision.onchange();
     ok(frame===1146&&record.panels[2].frames[frame].legs.some(edge),'fixed end face');
   }
   for(const terrain of ['blocks','stairs']){
     const chosen=records.find(r=>r.params.terrain===terrain&&r.baseline)??records.find(r=>r.params.terrain===terrain);
     await openRecord(chosen);
     ok(record&&same(request(),record.params),'terrain '+terrain);
     ok($('surfaces').rows.length===record.layout.length,'layout');
     seek(last());ok($('next').disabled,'last frame');
     if(chosen.baseline){
       const current=record,i=events[2].sweep[0]??frame;
       seek(i);
       $('revision').selectedIndex=1;await $('revision').onchange();
       ok(record!==current&&frame===i&&$('records').value===chosen.id&&same(request(),current.params),'archive replay');
       $('revision').selectedIndex=0;await $('revision').onchange();
       ok(record===current&&frame===i,'current replay');
     }
     if(terrain==='blocks'){
       const seed=$('seed0').value;$('roll').click();
       ok(seed!==$('seed0').value&&!record&&$('recording').hidden,'new seed clears previous recording');
     }
   }
   const current=mock(blocks,58),archive=mock(blocks,58);
   const choice={id:records.find(r=>r.params.terrain==='blocks').id,params:blocks,baseline:'old'};
   for(const p of [current,archive])for(const panel of p.panels){
     const f=panel.frames[30];
     Object.assign(f.legs[0],{sweepid:1,hit:0,surface:0});
     if(p===archive){f.reason=4;f.applied=false}
     else{
       Object.assign(f.legs[0],{sweepstate:3,sweepnz:.21,edgeid:-1});
       Object.assign(panel.frames[31].legs[1],{surface:-1,edgeid:1,hold:false,anchored:false});
     }
   }
   api=async key=>key==='record/old'?archive:current;
   await openRecord(choice);
   const revision=$('revision');
   ok(!revision.hidden&&revision.selectedIndex===0,'trace version');
   $('measurements').open=true;
   $('event').value='sweep';jump(true);
   ok(frame===30&&$('numbers').textContent.includes('0,2100')&&panels[0]('.badge').textContent.includes('по вертикали'),'box contact');
   const width=panels[0]('canvas').clientWidth;
   revision.selectedIndex=1;await revision.onchange();
   ok(record===archive&&frame===30&&$('records').value===choice.id&&panels[0]('canvas').clientWidth===width,'archive same frame and scale');
   ok(panels.every(el=>el('.badge').textContent.includes('Объёмная проверка'))&&$('numbers').textContent.includes('Контакт отклонён'),'legacy diagnostics');
   revision.selectedIndex=0;await revision.onchange();
   ok(record===current&&frame===30&&same(request(),choice.params),'resume fixed');
   $('event').value='edge';jump(true);
   ok(frame===31&&panels[1]('.badge').textContent.includes('торцом'),'swing over edge');
   archive.panels[0].frames[31].x+=1;
   await openRecord(choice,31);revision.selectedIndex=1;await revision.onchange();
   ok(record===current&&frame===31&&revision.selectedIndex===0&&$('message').classList.contains('warn'),'reject unmatched archive');
   const data=mock(stairs,58);
   for(const p of [stairs,blocks,slopes[2]]){
     show(mock(p,58),0);
     $('variant').value='boxes';$('variant').dispatchEvent(new Event('input',{bubbles:true}));
     ok(!record&&same(request(),{...p,boxes:true})&&!same(request(),p),'box selection '+p.terrain);
     $('variant').value='reach';$('variant').dispatchEvent(new Event('input',{bubbles:true}));
     ok(same(request(),{...p,boxes:true,shorten:30})&&!same({...p,boxes:true},request()),'reach selection '+p.terrain);
     const previous=request();
     $('variant').value='z';$('variant').dispatchEvent(new Event('input',{bubbles:true}));
     ok(same(request(),{...previous,finalz:true})&&!same(previous,request()),'z selection '+p.terrain);
     $('variant').value='lead';$('variant').dispatchEvent(new Event('input',{bubbles:true}));
     $('degrees').value=12.5;
     ok(same(request(),{...previous,finalz:true,lead:true,shorten:40,baseline:30,section:300,rate:25,degrees:12.5}),'lead selection '+p.terrain);
     const lead=request();
     $('variant').value='stride';$('variant').dispatchEvent(new Event('input',{bubbles:true}));
     ok(same(request(),{...lead,strideab:true}),'stride selection '+p.terrain);
     $('variant').value='lock';$('variant').dispatchEvent(new Event('input',{bubbles:true}));
     ok(same(request(),{...lead,lockab:true}),'lock selection '+p.terrain);
   }
   show(data,49);
   const coords=[],draw=path;
   path=(c,p,color,w,d)=>{if(w===2&&p.length===5)coords.push([p[1][0],p[0][1]]);draw(c,p,color,w,d)};
   $('trail').checked=true;$('measurements').open=true;
   for(const i of [49,50]){
     coords.length=0;render(i);
     const node=panels[0]('canvas'),x=node.clientWidth/2,h=node.clientHeight,k=Math.min(h/238,node.clientWidth/246);
     ok(Math.abs(coords[0][0]-x-(53-i)*k)<.01&&Math.abs(coords[0][1]-h*.68+(15-centers[i])*k)<.01,'anchor');
   }
   path=draw;
   ok(panels[0]('.badge').textContent.includes('Перепад')&&$('numbers').rows.length>10,'fallback');
   seek(57);ok(frame===57&&$('next').disabled&&$('current').classList.contains('warn'),'early stop');
   $('offset').value='-1,125';$('offset').dispatchEvent(new Event('input',{bubbles:true}));
   ok(!record&&$('recording').hidden&&request().offset==='-1,125','stale');
   for(const v of ['','1.2,3','NaN','+','1e999']){
     $('offset').value=v;let threw=false;
     try{request()}catch{threw=true}
     ok(threw,'bad offset');
   }
   // Interruption and retry are injected after testing actual cache reuse.
   let sent,fail=true;
   api=async(key,body)=>{
     if(key==='run'){sent=body;return {ok:true}}
     if(key==='state')return {token:'test',records:[{id:'one',params:sent}],result:'one',error:fail?'interrupted':''};
     return mock(sent,58);
   };
   $('offset').value='-1,125';
   await $('request').onsubmit(new Event('submit'));
   ok(!record&&$('message').textContent.includes('interrupted')&&!$('fields').disabled,'failed capture');
   fail=false;await $('request').onsubmit(new Event('submit'));
   ok(record&&frame===0&&sent.offset==='-1,125'&&record.params.clock==='clip','retry');
   $('clockUnit').value='game';$('clockUnit').dispatchEvent(new Event('input',{bubbles:true}));
   ok(!record&&$('recording').hidden,'clock change');
   $('offset').value='0.0123456789012345';await $('request').onsubmit(new Event('submit'));
   ok(record&&record.params.clock==='game'&&sent.offset==='0.0123456789012345','fractional game frames');
   for(const p of record.panels)p.frames[0].sources[0].curve='';
   render(0);ok($('sample').textContent.includes('Нет кривой'),'neutral status');
   record.panels[2].outcome='diverged';let rejected=false;
   try{show(record,0)}catch{rejected=true}
   ok(rejected,'divergence');
   verdict.textContent='PASS '+(live?'replay':'fixture')+' '+slopes.length+' slopes '+checks+' assertions '+innerWidth+'px';
 }catch(e){verdict.textContent='FAIL '+e.message+' '+e.stack}
 document.body.replaceChildren(verdict);
})()
"""


def raw_samples():
    result = {}
    for hz in (60, 90):
        with (OUT.parent / 'WeightedPelvis' / f'Capture{hz}.csv').open(encoding='utf-8-sig', newline='') as stream:
            for r in csv.DictReader(stream):
                if not r['trial'].endswith('_2') or r['side'] != '0' or r['anchored'] != '1':
                    continue
                mode, _, speed, grade, _, _ = r['trial'].split('_')
                key = '/'.join([mode, speed, grade, str(hz)])
                result.setdefault(key, [float(r[k]) for k in ['frame', 'ballx', 'ballz', 'balance', 'anchorx']])
    return result


def run(browser, mode=None):
    if mode not in (None, '--records'):
        raise ValueError('Use --records to test published measurements')
    page = (HERE / 'full.template').read_text(encoding='utf-8')
    script = CHECK.replace('__SAMPLES__', json.dumps(raw_samples() if mode else None))
    page = page.replace('\nrefresh(true);', '\n' + script).encode()

    class TestPage(Handler):
        def do_GET(self):
            if self.path == '/' and self.local():
                return self.send(page, html=True)
            return super().do_GET()

    with ThreadingHTTPServer(('127.0.0.1', 0), TestPage) as server, tempfile.TemporaryDirectory() as profile, \
            patch('full_library.capture', side_effect=AssertionError('unexpected cache miss')) as launch:
        server.bench = Bench()
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            for width in (1440, 520):
                args = [browser, '--headless=new', '--disable-gpu', '--disable-background-networking',
                        '--disable-extensions', '--no-first-run', '--disable-sync', '--user-data-dir=' + profile,
                        f'--window-size={width},950', '--virtual-time-budget=120000', '--dump-dom',
                        f'http://127.0.0.1:{server.server_port}/']
                result = subprocess.run(args, capture_output=True, timeout=240)
                dom = result.stdout.decode('utf-8', 'replace')
                verdict = dom.split('<p id="verdict">')[-1].split('</p>')[0][:500]
                print(verdict, flush=True)
                if result.returncode or not verdict.startswith('PASS '):
                    raise SystemExit(1)
                launch.assert_not_called()
                if mode and not server.bench.result:
                    raise AssertionError('No verified result from live submission')
        finally:
            server.shutdown()


if __name__ == '__main__':
    run(*sys.argv[1:])
