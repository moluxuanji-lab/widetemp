/* Source-equivalent labels and QPainter outlines; all HTML interpolations escape data. */
'use strict';
const $=s=>document.getElementById(s),e=s=>String(s??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c])),ar=(n,f)=>Array.from({length:n},(_,i)=>f(i)),seq=(n,f)=>ar(n,f).join(''),d2=i=>('0'+i).slice(-2);
const pages=[['maintenance','设备维护',7],['history','数据曲线',6],['can','CAN 通信',1],['settings','设置',9]];
const outlines=['<rect x="2.5" y="3" width="13" height="10" rx="1.5"/><path d="M9 13v2M6 15h6"/>','<path d="M9 3v9M5 8l4 4 4-4M3 15h12"/>','<path d="M9 3v9M5 7l4-4 4 4M3 15h12"/>','<path d="M9 2.5L16 15H2zM9 7v3M9 12.5h.01"/>','<path d="M2.5 4H7l2 2h6.5v8H2.5z"/>','<rect x="3" y="4" width="12" height="9" rx="1.5"/><path d="M6 10v3m3-3v3m3-3v3"/>','<circle cx="9" cy="9" r="6.5"/><path d="M9 6v3l2.5 1.5"/>','<rect x="2.5" y="3" width="13" height="12" rx="2"/><path d="M4.5 9H7l1-2.5 2 4.5 1-2h2.5"/>','<path d="M3 5h4m3 0h5M3 9h7m3 0h2M3 13h2m3 0h7"/><circle cx="8.5" cy="5" r="1.5"/><circle cx="11.5" cy="9" r="1.5"/><circle cx="6.5" cy="13" r="1.5"/>','<circle cx="9" cy="9" r="2.5"/><circle cx="9" cy="9" r="5.8"/>'+seq(8,i=>'<path transform="rotate('+i*45+' 9 9)" d="M9 14.8v2.1"/>')];
const ico=n=>'<svg class="ico" viewBox="0 0 18 18" aria-hidden="true">'+outlines[n]+'</svg>';
const title=t=>'<h1>'+e(t)+'</h1>',card=(t,h)=>'<section class="card"><h2>'+e(t)+'</h2>'+h+'</section>',quiet=t=>'<p class="quiet">'+e(t)+'</p>',row=h=>'<div class="row">'+h+'</div>',act=h=>'<div class="actions">'+h+'</div>',field=(n,i,h,cls='')=>'<div class="field'+(cls?' '+cls:'')+'"><label for="'+i+'">'+e(n)+'</label>'+h+'</div>',q=n=>n?' data-q="Q'+String(n).padStart(3,'0')+'"':'',dis=x=>x?' disabled':'';
function btn(i,t,n=0,d=false,c='',attrs=''){return '<button type="button" id="'+i+'" class="'+c+'"'+q(n)+dis(d)+' '+attrs+'>'+e(t)+'</button>'}
function sel(i,a,v,n,d=false,name=''){return '<select id="'+i+'"'+q(n)+dis(d)+(name?' aria-label="'+e(name)+'"':'')+'>'+a.map(o=>{let [k,t]=Array.isArray(o)?o:[o,o];return '<option value="'+e(k)+'"'+(String(k)===String(v)?' selected':'')+'>'+e(t)+'</option>'}).join('')+'</select>'}
function inp(i,v,n,ph='',name=''){return '<input type="text" id="'+i+'"'+q(n)+' value="'+e(v)+'" placeholder="'+e(ph)+'"'+(name?' aria-label="'+e(name)+'"':'')+'>'}
function spin(i,v,a,b,n,label,minus='减小'+label,plus='增大'+label,d=false){return '<span class="spin"><input type="number" id="'+i+'"'+q(n)+' value="'+e(v)+'" min="'+a+'" max="'+b+'" step="1" aria-label="'+e(label)+'"'+dis(d)+'>'+[-1,1].map((st,k)=>'<button type="button" data-step="'+st+'" data-for="'+i+'" title="'+e(k?plus:minus)+'" aria-label="'+e(k?plus:minus)+'"'+dis(d||(k?Number(v)>=b:Number(v)<=a))+'>'+(k?'+':'−')+'</button>').join('')+'</span>'}
function kv(labels,vals=[],single=false){return '<div class="kv'+(single?' single':'')+'">'+labels.map((n,i)=>'<span class="quiet">'+e(n)+'</span><b>'+e(vals[i]??'——')+'</b>').join('')+'</div>'}
function table(head,rows,section='',selected=-2){return '<div class="tablescroll"><table class="'+(selected>=-1?'historytable':'')+'" id="'+section+'"><thead><tr>'+head.map(t=>'<th scope="col">'+e(t)+'</th>').join('')+'</tr></thead><tbody>'+rows.map((r,i)=>'<tr'+(selected>=-1?' data-row="'+i+'" tabindex="0" aria-selected="'+(i===selected)+'"':'')+'>'+r.map(v=>'<td>'+e(v)+'</td>').join('')+'</tr>').join('')+'</tbody></table></div>'}
function chrome(){let nav=a=>a.map(([i,t,n])=>'<button type="button" id="nav-'+i+'" data-nav="'+i+'"'+q(pages.findIndex(p=>p[0]===i)+1)+' title="'+t+'" aria-label="'+t+'"'+(S.page===i?' aria-current="page"':'')+'>'+ico(n)+'<span>'+t+'</span></button>').join('');$('nav').innerHTML=nav(pages.slice(0,-1));$('foot').innerHTML=nav(pages.slice(-1));document.querySelector('aside').classList.toggle('compact',S.compact);$('fold').setAttribute('aria-expanded',String(!S.compact));document.documentElement.classList.toggle('dark',S.editTheme==='深色'||S.editTheme==='跟随系统'&&matchMedia('(prefers-color-scheme:dark)').matches)}
const canBack=n=>btn('can-back','‹ 返回 CAN 通信',n,false,'back','aria-label="返回 CAN 通信菜单"');
function canMenu(){
 return title('CAN 通信')+
  [['gateway','CAN 网关','通道、波特率',5,60],['rx','CAN 接收','探测器、设备状态',1,61],['tx','CAN 发送','温度、时间',2,62]]
   .map(([id,t,h,n,j])=>'<button type="button" class="menu" id="enter-'+id+'" title="'+h+'" aria-label="'+t+'" aria-description="'+h+'"'+q(j)+'>'+ico(n)+'<span class="menu-text"><b>'+t+'</b><small>'+h+'</small></span><i>›</i></button>').join('')
}
function gateway(){
 const opened=S.canOpen,mask=S.canRunning;
 const channelRow=(name,id,ch)=>{
  const isAll=ch===2;
  const running=isAll?mask!==0:Boolean(mask&(1<<ch));
  const startDisabled=isAll?mask!==0:running;
  const stopDisabled=!running;
  const cfg=isAll?null:canCfg(ch);
  const head=isAll
   ?'<span>'+e(name)+'</span>'
   :'<label class="check"><input type="radio" name="canRoute" id="can-route-'+ch+'" value="'+ch+'"'+(running?'':' disabled')+(canReady()&&S.canSelected===ch?' checked':'')+' aria-label="使用 CAN'+ch+' 收发"> CAN'+ch+'</label>';
  const detail=(!isAll&&running)?quiet(cfg.rate+' kbit/s · '+(cfg.listenOnly?'只听':'正常')):'';
  return '<div class="can-ch-row">'+head+'<div class="can-ch-actions">'+
   btn('can-start-'+id,'启动',0,startDisabled,'','aria-label="启动'+name+'"')+
   btn('can-stop-'+id,'停止',0,stopDisabled,'','aria-label="停止'+name+'"')+
  '</div></div>'+detail;
 };
 return canBack(63)+title('CAN 网关')+
  card('设备管理',
   field('设备类型','can-type',sel('can-type',['USBCAN-2E-U'],'USBCAN-2E-U',0,opened,'设备类型'))+
   field('设备索引','can-index',sel('can-index',ar(8,i=>[i,String(i)]),S.canIndex,0,opened,'设备索引'))+
   act(btn('can-device',opened?'关闭设备':'打开设备',64,false,'primary'))
  )+
  (opened?card('CAN 通道',
   channelRow('全部通道','all',2)+
   channelRow('CAN0','0',0)+
   channelRow('CAN1','1',1)
  ):'')+
  (S.canError?'<p id="can-gateway-error" class="notice danger">'+e(S.canError)+'</p>':'')
}
function rx(){
 let v=S.rx&&S.rxReady&&canReady();
 let groups=[
  ['通信信息',['CAN 来源','生命信号','软件版本']],
  ['报警与设备',['系统报警 1','系统报警 2','电磁阀','探测器离线','灭火剂泄漏']],
  ['传感器故障',['温度传感器','CO 传感器','烟雾传感器']]
 ];
 return canBack(65)+title('CAN 接收')+
  card('运行状态',
   '<div class="rx-actions">'+
    btn('rx-start',S.rx?'停止监听':'开始监听',14,false,'primary')+
    '<span id="rx-status" class="rx-status '+e(S.rxTone)+'">'+e(S.rxStatus)+'</span>'+
   '</div>'+
   '<div class="can-groups">'+groups.map(([t,ks],j)=>'<div><h3>'+t+'</h3>'+ks.map((k,i)=>'<div class="canrow"><span>'+k+'</span>'+e(v?(j===0?[canSource(),'1','1.0'][i]:j===1&&i===2?'未启动':'正常'):'——')+'</div>').join('')+'</div>').join('')+'</div>'
  )+
  card('探测器数据',table(['编号','温度 (℃)','CO (ppm)','火警','离线','温度故障','烟雾故障','CO 故障'],ar(8,i=>[d2(i+1),...(v?['23','0','正常','正常','正常','正常','正常']:Array(7).fill('——'))])))
}
function tx(){
 const writable=canWritable();
 const maxTemp=S.txHigh?200:79;
 return canBack(66)+title('CAN 发送')+
  '<p class="notice danger" id="tx-warn">▲ 警示：仅限台架。接真实控制器时，高温帧可能引发真实火警与喷放；时间帧改写控制器时钟。</p>'+
  card('仿真参数',
   '<label class="check"><input type="checkbox" id="tx-sim"'+(S.txSim?' checked':'')+(writable?'':' disabled')+'> 启用仿真发送（需确认）</label>'+
   '<label class="check"><input type="checkbox" id="tx-high"'+(S.txHigh?' checked':'')+(writable?'':' disabled')+'> 允许 ≥ 80 ℃ 高温仿真（需确认）</label>'+
   field('温度值（℃）','temp',spin('temp',S.temp,0,maxTemp,17,'温度值（℃）','降低温度值','提高温度值'))+
   field('电池柜编号','cab',sel('cab',ar(4,i=>[i+1,(i+1)+'号电池柜']),S.cab,16))+
   field('本机时间','clock','<span id="clock">'+(S.clock||'——')+'</span>')+
   act(btn('tx-start','开始发送',18,!writable||!S.txSim||S.tx,'primary')+btn('tx-stop','停止发送',19,!S.tx))
  )+
  card('发送状态','<p id="tx-status">'+e(S.txStatus)+'</p><p id="tx-detail">'+e(S.txDetail||canStatusText())+'</p>')
}
