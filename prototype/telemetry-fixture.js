/* Decoded snapshots only. No socket, packets, or access to a device. */
'use strict';
const SCENARIOS=['standard','detector-states','reconnect','legacy','config-invalid','config-busy','config-write-rejected','index-empty','timeout','transfer-error'];
const requestedFixture=new URLSearchParams(location.search).get('fixture'),FIX=SCENARIOS.includes(requestedFixture)?requestedFixture:'standard';
const blanks=()=>[null,null,null];
function decodeView(prev,frame,time){
 const old=prev||{},series=old.series||[];let known=old.known||{v:blanks(),f:blanks(),online:false};
 const {link,valid=false,values=blanks(),faults=blanks()}=frame;let v=blanks(),f=blanks();
 if(link==='已屏蔽'||link==='无此槽')known={v:blanks(),f:blanks(),online:false};
 if(link==='在线'){
  if(!known.online)known={v:blanks(),f:blanks(),online:false};
  if(valid){f=[...faults];v=values.map((n,i)=>f[i]?null:n);for(let i=0;i<3;i++){if(v[i]!=null)known.v[i]=v[i];if(f[i]!=null)known.f[i]=f[i]}}
 }else if(link==='离线'){v=[...known.v];f=[...known.f]}
 known.online=link==='在线';const raw=link==='在线'&&valid?f.reduce((n,b,i)=>n+(b?[8,2,4][i]:0),0):null;
 if(time!=null){series.push(raw==null?null:[...v,raw,time]);if(series.length>300)series.shift()}
 return {link,valid,values:v,faults:f,off:link==='离线',raw,series,known};
}
function frame(slot,tick){
 const normal={link:'在线',valid:true,values:[23+slot+Math.round(Math.sin(tick/4)),slot,1+slot],faults:[false,false,false]};
 if(FIX==='detector-states'){
  if(slot===0)return {...normal,values:[-40,516,2047]};
  if(slot===1)return {link:'已屏蔽'};if(slot===2)return {link:'无此槽'};
  if(slot===3)return {link:'在线',valid:false};if(slot===4)return {link:'未知'};
  if(slot===5){if(tick%4===0)return {link:'离线'};return {...normal,faults:tick%4===3?[true,true,true]:[false,false,false]}}
  if(slot===6)return {...normal,values:[-40,516,2047],faults:[false,true,false]};
 }
 if(slot===1&&tick%8>=5)return {link:'离线'};if(slot===2)normal.faults=[true,tick%8>=2,tick%8>=4];return normal;
}
function saveHistory(){
 S.historyError=save('history',S.history)?'':'本机记录未保存。请检查浏览器存储权限和可用空间。';
 // The MCU log table is not redrawn by the live timer.
 if(current()==='history'&&S.ht==='mcu'){
  const status=$('history-recording-status');
  status.textContent=S.historyError;status.hidden=!S.historyError;
 }
}
function gapAtDisconnect(){
 S.samples=Array.from({length:8},(_,i)=>decodeView(S.samples[i],{link:'离线'},Date.now()));
 if(S.historyStream){S.historyStream=false;S.history.unshift([new Date().toISOString(),null,null,null,null,null,'采样流中断（本机标记）']);saveHistory()}
}
function retryDemo(epoch,attempt=0){
 if(S.mbEpoch!==epoch)return;const wait=[1,2,4,8,10][Math.min(attempt,4)];
 S.mb='retry';S.detState='连接已断开';S.mbStatus=(attempt?'连接超时':'连接已中断')+'，数据失效，'+wait+' 秒后重连';
 if(!attempt)gapAtDisconnect();if(current()==='modbus')fresh();
 setTimeout(()=>{
  if(S.mbEpoch!==epoch)return;S.mb='connecting';S.mbStatus='正在重连，数据失效';if(current()==='modbus')fresh();
  setTimeout(()=>{if(S.mbEpoch!==epoch)return;if(attempt<2){retryDemo(epoch,attempt+1);return}
   S.samples=[];S.detState='等待读取探测器';S.mbStatus='已连接，等待读取';if(current()==='modbus')fresh();
   setTimeout(()=>{if(S.mbEpoch!==epoch)return;S.mb='on';S.mbStatus='在线，数据有效';sample();if(current()==='modbus')fresh()},130);
  },240);
 },wait*1000);
}
function livePoints(series,metric){const pts=[];let last=null;for(const z of series){if(!z||z[metric]==null){pts.push(null);last=null;continue}const t=z.at(-1);if(last!==null&&(t<=last||t-last>3000))pts.push(null);pts.push([t,z[metric]]);last=t}return pts}
