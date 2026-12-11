'use strict';
function historyPoints(local,detector,field){
 const points=[];const gap=()=>{if(points.length&&points.at(-1)!==null)points.push(null)};
 const add=(t,v)=>{if(!Number.isFinite(t)||!Number.isFinite(v)){gap();return}if(points.at(-1)&&t<points.at(-1)[0])gap();points.push([t,v])};
 if(local){
  let batch='',seen=false;
  for(const r of S.history.slice(0,1000).reverse()){
   if(!r[1]){gap();batch='';seen=false;continue}
   if(r[0]!==batch){if(batch&&!seen)gap();batch=r[0];seen=false}
   if(r[1]===detector){seen=true;add(Date.parse(r[0]),r[2+field])}
  }
 }else{
  let file='',line=0;
  for(const r of S.mcu){if(r[0]!==file||r[1]!==line+1)gap();file=r[0];line=r[1];add(Date.parse(r[2].replace(' ','T')+'Z'),r[field===2?19:3+(detector-1)*2+field])}
 }
 return points;
}
function drawTrend(samples,label,empty,clock){
 const flat=samples.filter(Boolean);if(!flat.length)return '<div class="chart">'+quiet(empty)+'</div>';
 let start=Infinity,end=-Infinity,low=Infinity,high=-Infinity;
 for(const [t,v] of flat){start=Math.min(start,t);end=Math.max(end,t);low=Math.min(low,v);high=Math.max(high,v)}
 if(start===end){start-=500;end+=500}if(low===high){low--;high++}
 let path='',dots='',pen=false,last=null;
 const dot=()=>{if(last)dots+='<path d="M'+last+'l.1 0" stroke-linecap="round" stroke-width="4" vector-effect="non-scaling-stroke"/>';last=null};
 for(const point of samples){if(!point){dot();pen=false;continue}const xy=((point[0]-start)/(end-start)*1000).toFixed(2)+' '+((high-point[1])/(high-low)*100).toFixed(2);path+=(pen?'L':'M')+xy;last=pen?null:xy;pen=true}
 dot();const time=t=>clock==='live'?new Date(t).toLocaleTimeString('en-GB'):new Date(t).toISOString().slice(5,19).replace('T',' ');
 const head=clock==='live'?label:label+' · '+(clock==='utc'?'UTC':'MCU 时间（无时区）');
 return '<div class="chart plot"><div class="plot-caption">'+e(head)+'</div><span class="y hi">'+e(+high.toPrecision(6))+'</span><span class="y lo">'+e(+low.toPrecision(6))+'</span><svg class="trace" aria-label="'+e(head)+'" viewBox="0 0 1000 100" preserveAspectRatio="none"><g fill="none" stroke="var(--accent)"><path d="'+path+'" stroke-width="2" vector-effect="non-scaling-stroke"/>'+dots+'</g></svg><div class="plot-time"><span>'+time(start)+'</span><span>'+time(end)+'</span></div></div>';
}
