/* Reserve columns by decoded range; do not make positions jump with live readings. */
'use strict';
const ruler=document.createElement('canvas').getContext('2d');
function width(el,text,px,ratio=1){
 const cs=getComputedStyle(el);ruler.font=cs.fontWeight+' '+px+'px '+cs.fontFamily;return ruler.measureText(text).width*ratio;
}
function fitReadouts(){
 document.querySelectorAll('.det .reading').forEach(grid=>{
  const wide=['-40.0','516.0','2047.0'],gap=parseFloat(getComputedStyle(grid).columnGap)||0;
  const items=Array.from(grid.children).map((cell,i)=>{
   const e=cell.querySelector('.datum'),n=e.querySelector('strong'),u=e.querySelector('small'),preset=pref.units[i].pick!=='自定义标签';
   const cs=getComputedStyle(cell),pad=(parseFloat(cs.paddingLeft)||0)+(parseFloat(cs.borderLeftWidth)||0);
   return {e,n,u,preset,min:Math.max(58,preset?Math.ceil(width(n,wide[i],14,.93)+width(u,unit(i),10,.92)+6):0)+pad};
  });
  const room=grid.clientWidth-gap*2, total=items.reduce((x,y)=>x+y.min,0);
  let ws=items.map(t=>t.min),left=room,open=ws.map((_,i)=>i);
  while(open.length){
   const average=left/open.length,constrained=open.filter(i=>ws[i]>average);
   if(!constrained.length){for(const i of open)ws[i]=average;break}
   if(constrained.length===open.length)break;
   for(const i of constrained){left-=ws[i];open=open.filter(j=>i!==j)}
  }
  if(total>room)ws=ws.map(w=>w*room/total);
  grid.style.setProperty('--readout-columns',ws.map(w=>Math.max(0,w).toFixed(2)+'px').join(' '));
  items.forEach(({e,n,u,preset})=>{
   if(u.hidden)return;
   const value=n.textContent,label=u.textContent;let choice;
   outer:for(const [uf,ns,us,min] of [[11,1,1,14],[10,.93,.92,14],[10,.90,.88,13]]){
    for(let nf=24;nf>=min;nf--){choice={uf,nf,ns,us};let wanted=width(u,label,uf,us);
     if(!preset)wanted=Math.min(wanted,width(u,'mg/m³',uf,us));
     if(Math.ceil(width(n,value,nf,ns))+Math.ceil(wanted)+4<=e.clientWidth)break outer}
   }
   const {uf,nf,ns,us}=choice;
   n.style.fontSize=nf+'px';u.style.fontSize=uf+'px';
   const spacing=(el,t,px,r)=>t.length?width(el,t,px)*(r-1)/t.length:0;
   n.style.letterSpacing=spacing(n,value,nf,ns)+'px';u.style.letterSpacing=spacing(u,label,uf,us)+'px';
  });
 });
}
let fitFrame=0;
function scheduleFit(){cancelAnimationFrame(fitFrame);fitFrame=requestAnimationFrame(fitReadouts)}
new ResizeObserver(scheduleFit).observe(document.documentElement);
document.fonts.ready.then(scheduleFit);
