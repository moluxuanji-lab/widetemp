'use strict';
const liveNetwork={...pref.net};
const screens={controller,rx,tx,fire,maintenance,modbus,transfer,ether,history:historyPage,device,settings};
const current=()=>S.page==='maintenance'?S.maint:S.page;
function draw(focus=''){const main=$('content'),y=main.scrollTop,active=focus||document.activeElement?.id||'';chrome();main.innerHTML=screens[current()]();main.dataset.page=current();main.classList.toggle('qt-scroll',main.scrollHeight>main.clientHeight+1);main.scrollTop=y;if(current()==='modbus')scheduleFit();if(active&&$(active)&&!$(active).disabled)$(active).focus({preventScroll:true});}
function fresh(){if($('dlg').open)return;if(['modbus','history'].includes(current()))updateLiveView();else if(!document.activeElement?.matches('input,select,textarea'))draw()}
function nav(id){S.page=id;draw('nav-'+id);$('content').scrollTop=0}
let cb=null,onCancel=null;
function dialog(t,html,ok,fn,cancel='取消',initialCancel=true){const d=$('dlg');if(d.open)d.close();onCancel=null;$('dlgtitle').textContent=t;$('dlgbody').innerHTML=html;$('dlgactions').innerHTML=(cancel?btn('dlg-cancel',cancel):'')+btn('dlg-ok',ok);cb=fn;d.showModal();(initialCancel&&cancel?$('dlg-cancel'):$('dlg-ok')).focus()}
function warning(t,m){dialog(t,quiet(m),'确定',()=>{},'',false)}
function pick(accept,multi,fn){let f=document.createElement('input');f.type='file';f.accept=accept;f.multiple=multi;f.id='file-picker';$('io').replaceChildren(f);f.addEventListener('change',async()=>{try{let files=[...f.files];if(files.length)await fn(files)}catch(err){warning('读取失败',String(err.message||err))}},{once:true});f.click()}
function download(name,body,type){let a=document.createElement('a'),url=URL.createObjectURL(new Blob([body],{type}));a.href=url;a.download=name;document.body.append(a);a.click();a.remove();setTimeout(()=>URL.revokeObjectURL(url),3000)}
function exportAs(t,defaultName,ext,make,done,format){dialog(t,field('文件名','filename',inp('filename',defaultName,0))+'<p class="quiet">'+e(format)+'</p>','保存',()=>{let name=($('filename')?.value||'').trim().split(/[\\/]/).at(-1);if(!name)return;if(!name.toLowerCase().endsWith(ext))name+=ext;const go=()=>{download(name,make(),ext==='.csv'?'text/csv;charset=utf-8':'application/json');S.names.add(name);done?.();draw()};if(S.names.has(name)){setTimeout(()=>dialog(t,quiet(name+' 已存在。要覆盖这个'+(ext==='.csv'?' CSV':'')+'文件吗？'),'覆盖',go),0)}else go()},'取消',false);$('filename').focus();$('filename').select()}
function persist(k,value,error){const updated={...pref,[k]:value};if(!save('preferences',updated)){S.note[k]=error;return false}pref[k]=value;return true}
function ioLog(t){S.transferLog+=(S.transferLog?'\n':'')+t}
function xfer(kind){if(S.busy)return;if(kind==='put'&&!S.payload){ioLog('请选择要上传的文件');draw();return}if(kind==='get'&&(!S.files.length||S.logTarget!==pref.target)){ioLog('请先点击“选择日志文件”(btnSelectFile_2) 获取索引并选择文件');draw();return}let token=++S.transferToken,items=kind==='get'?[...S.files]:[S.payload.name],endpoint=pref.target;S.busy=true;S.progress=0;S.progressStarted=true;S.result='';S.downloads=[];ioLog(kind==='get'?'开始GET(1/'+items.length+'): log/'+items[0]+' -> '+items[0]:'开始PUT: '+items[0]+' -> '+(S.progType?'download':'factory')+'/'+items[0]);draw();let timer=setInterval(()=>{if(token!==S.transferToken){clearInterval(timer);return}S.progress=Math.min(100,S.progress+20);if(FIX==='transfer-error'&&S.progress===40){clearInterval(timer);S.busy=false;S.result='传输失败：请检查网络、服务器、文件路径或权限';expireTransferTip();if(current()==='transfer')fresh();return}if(S.progress===100){clearInterval(timer);S.busy=false;S.result=kind==='put'?(S.progType?'应用程序':'出厂程序')+' 传输完成':'日志下载完成，共'+items.length+'个，保存到：浏览器下载目录';ioLog(S.result);expireTransferTip();if(kind==='get'){S.downloads=items;for(const [i,name] of items.entries())download(name,FIXLOG(i),'text/plain')}}if(current()==='transfer')fresh()},160)}
function clearMb(t='已断开'){
 ++S.mbEpoch;S.mb='off';S.mbStatus=t;S.detState='连接已断开';gapAtDisconnect();
 if(S.mbTarget!==pref.target){S.samples=[];S.detState='等待读取探测器'}
 S.ticks=0;
}
function sample(){
 ++S.ticks;if(FIX==='legacy'){S.detState='当前固件未提供探测器数据';return}
 const selected=S.sel.local>=0?S.history[S.sel.local]:null,time=new Date(),iso=time.toISOString();
 S.detState='收到快照（'+stamp().slice(-8)+'）';let rows=0;
 for(let i=0;i<8;i++){
  const z=decodeView(S.samples[i],frame(i,S.ticks),+time);S.samples[i]=z;
  if(z.raw!==null){S.history.unshift([iso,i+1,...z.values,z.raw,z.raw?'探测器自报故障（保留原码）':'无自报故障']);rows++}
 }
 if(rows){S.sessionSample=true;S.historyStream=true}
 if(selected)S.sel.local=S.history.indexOf(selected);
 if(!save('history',S.history))S.historyError='本机记录未保存：浏览器本地存储空间不足或不可用。';
 if(FIX==='reconnect'&&!S.simulatedLoss&&S.ticks===2){S.simulatedLoss=true;retryDemo(S.mbEpoch)}
}
S.mbEpoch=0;
function mbConnect(){
 const token=++S.mbEpoch;S.simulatedLoss=false;S.mb='connecting';S.detState='等待读取探测器';
 S.samples=[];S.mbStatus='连接中';S.mbTarget=pref.target;draw();
 setTimeout(()=>{
  if(S.mbEpoch!==token)return;
  if(FIX==='timeout'||S.mbTarget.endsWith('.254'))clearMb('连接超时，请检查网线和设备后手动重试');
  else{S.mb='on';S.mbStatus='在线，数据有效';sample()}
  if(current()==='modbus')fresh();
 },320);
}
function expireTransferTip(){
 const t=S.transferToken;setTimeout(()=>{if(t===S.transferToken&&!S.busy){S.result='';if(current()==='transfer')fresh()}},5000);
}
function pickLogs(){
 const t=++S.transferToken;
 S.files=[];S.logTarget=pref.target;S.progress=0;S.progressStarted=true;S.busy=true;S.result='';ioLog('开始GET: log/index.txt -> index.txt (索引文件)');draw();
 setTimeout(()=>{
  if(t!==S.transferToken)return;S.busy=false;S.progress=100;
  if(FIX==='index-empty'){S.result='index.txt 解析后没有任何合法日志文件名';expireTransferTip();fresh();return}
  const names=['data.log',...ar(95,i=>'data_'+i+'.log')];
  dialog('选择要下载的日志（可多选）','<div class="logchoices">'+names.map(n=>'<label><input type="checkbox" name="pick-log" value="'+e(n)+'"> '+e(n)+'</label>').join('')+'</div>','确定',()=>{
   S.files=[...document.querySelectorAll('[name=pick-log]:checked')].map(c=>c.value);
   ioLog(S.files.length?'已选择日志：'+S.files.join(', '):'未选择任何日志文件');
   if(S.files.length){S.result='索引读取完成，请点击“下载”开始';expireTransferTip()}draw();
  });
  onCancel=()=>{ioLog('未选择任何日志文件');draw()};draw();
 },240);
}
function ethLog(t){S.ethLog+='['+stamp()+'] '+t+'\n';const out=$('eth-log');if(out){out.value=S.ethLog;out.scrollTop=out.scrollHeight}}
function ethConnect(){
 ethLog('正在连接到 '+S.etherIp+':'+S.port+' ...');if(!ip(S.etherIp)||S.etherIp.endsWith('.254')){ethLog('套接字错误：连接失败');return}
 S.eth=true;S.ethSeen=true;ethLog('TCP 已连接。');ethSequence(true);
}
function ethSequence(auto){
 const seq=S.ethSequence=(S.ethSequence||0)+1;ethLog((auto?'自动':'手动')+'：开始发送配置序列（按回显 ACK 推进）。');
 ethLog('1）设置 CAN1 目标主机 IP = '+S.bmsIp+'（等待回显 ACK）');
 ['2）保存参数到 EEPROM（等待回显 ACK）','3）重启（等待 6 秒后设备重启生效）','等待 3 秒以完成重启...','发送序列完成。'].forEach((m,i)=>
  setTimeout(()=>{if(S.eth&&seq===S.ethSequence)ethLog(m)},[240,480,490,3590][i]));
}
$('dlg').addEventListener('cancel',()=>{const rejected=onCancel;onCancel=null;cb=null;rejected?.()});
function deviceRead(){if(S.cfgBusy)return;const target=pref.target;S.cfgBusy=true;S.cfgStatus='正在读取设备…';draw();setTimeout(()=>{S.cfgBusy=false;if(FIX==='legacy'||FIX==='config-invalid'){S.cfgRead='';S.cfgShown=false;S.cfgStatus=FIX==='legacy'?'此固件不支持整组配置。':'设备原有配置缺失或无效。请先核对设备配置，禁止写入。'}else if(target!==pref.target||target.endsWith('.254')){S.cfgRead='';S.cfgStatus='读取失败，请检查维护连接后重试。'}else{S.cfgRead=target;S.cfgShown=true;S.cfg=clone(S.devices[target]||DEFS);S.cfgStatus='已读取整组配置，这是保存值。';S.draftStatus='本机草稿未保存。'}if(current()==='device')fresh()},300)}
function deviceWrite(value){if(!S.cfgRead||S.cfgRead!==pref.target||S.cfgBusy)return;if(validCfg(value)){warning('配置无效','二级温度阈值必须高于一级。');return}const dest=S.cfgRead,copy=clone(value);S.cfgBusy=true;S.cfgStatus='正在保存整组配置，等待设备确认。';draw();setTimeout(()=>{S.cfgBusy=false;if(FIX==='config-busy'||FIX==='config-write-rejected'){S.cfgRead='';S.cfgShown=false;S.cfgStatus=FIX==='config-busy'?'设备忙，请读取后再操作。':'设备拒绝写入或未能确认持久化，请重新读取。'}else if(dest!==pref.target||dest.endsWith('.254')){S.cfgRead='';S.cfgStatus='写入结果未知，设备可能已保存。请先读取设备，勿直接重写。'}else{S.devices[dest]=copy;S.cfg=clone(copy);S.cfgStatus='整组配置已保存并读回确认，重启后生效。'}if(current()==='device')fresh()},300)}
const localCsvHead=['time_utc','detector','temperature_c','smoke_mg_m3','co_ppm','status_code','status_text'];const mcuCsvHead=['source_file','source_line','mcu_time_local',...ar(8,i=>['detector_'+(i+1)+'_temp_raw','detector_'+(i+1)+'_smoke_raw']).flat(),'bms_temp_raw'];
function press(id){
if(id==='dlg-cancel'){$('dlg').close();cb=null;const f=onCancel;onCancel=null;f?.();return}if(id==='dlg-ok'){let fn=cb;cb=null;$('dlg').close();fn?.();return}
if(id==='fold'){S.compact=!S.compact;draw(id);return}if(id.startsWith('nav-')){nav(id.slice(4));return}
if(id.startsWith('enter-')){S.maint=id.slice(6);draw('maint-back');$('content').scrollTop=0;return}if(id==='maint-back'){let before=S.maint;S.maint='maintenance';draw('enter-'+before);$('content').scrollTop=0;return}
if(id==='ctrl-start'||id==='rx-start'){let k=id==='ctrl-start'?'ctrl':'rx';S[k]=true;S[k+'Ready']=false;S[k+'Status']=k==='ctrl'?'系统已启动':'已开始监控';setTimeout(()=>{if(!S[k])return;S[k+'Ready']=true;if(current()===(k==='ctrl'?'controller':'rx'))fresh()},350)}
else if(id==='ctrl-stop'||id==='rx-stop'){let k=id==='ctrl-stop'?'ctrl':'rx';S[k]=false;S[k+'Ready']=false;S[k+'Status']=k==='ctrl'?'系统未启动':'已停止监控'}
else if(id==='tx-start'||id==='tx-stop'){S.tx=id==='tx-start';S.txStatus=S.tx?'正在发送':'持续发送已停止';S.txDetail='';S.flip=false}
else if(id.startsWith('fire-')){if(id==='fire-once')S.fireStatus='报文已发送';else if(id==='fire-start'){S.periodic=true;S.fireStatus='持续发送已启动'}else if(id==='fire-stop'){S.periodic=false;S.fireStatus='持续发送已停止'}else return}
else if(id==='mb-connect'){mbConnect();return}else if(id==='mb-disconnect'){clearMb()}else if(id==='mb-restart'){const dest=S.mbTarget;dialog('确认重启',quiet('重启会暂时中断设备通信。确认重启 '+dest+'？'),'重启',()=>{if(S.mb==='on'&&S.mbTarget===dest&&dest===pref.target)clearMb('设备已接受重启请求，请重新连接确认');draw()});return}
else if(id==='pick-rbl'){pick('.rbl',false,files=>{S.payload=files[0];draw()});return}
else if(id==='pick-logs'){pickLogs();return}
else if(id==='download-logs'||id==='upload'){xfer(id==='upload'?'put':'get');return}
else if(id==='stop-transfer'){S.transferToken++;S.busy=false;S.progress=0;S.progressStarted=true;S.files=[];S.logTarget='';S.downloads=[];S.result='已取消传输';ioLog(S.result);expireTransferTip()}
else if(id==='clear-transfer'){S.transferLog=''}else if(id.startsWith('save-log-')){let n=+id.slice(9);download(S.downloads[n],FIXLOG(n),'text/plain');return}
else if(id==='eth-connect'){if(S.eth){S.eth=false;++S.ethSequence;ethLog('正在断开连接...');ethLog('TCP 已断开。')}else ethConnect()}
else if(id==='eth-send'){if(S.eth)ethSequence(false);else{ethLog('尚未连接，请先连接。');ethConnect()}}else if(id==='clear-eth'){S.ethLog=''}
else if(id.startsWith('ht-')){S.ht=id.slice(3)}
else if(id==='refresh-history'){S.history=stored('history',S.history)}
else if(id==='import-mcu'){pick('.log',true,async files=>{let rows=[],skip=0,bytes=0,errors=[],fatal='';S.mcu=[];if(files.length>96)fatal='Choose at most 96 MCU files per import.';for(let f of files){if(fatal)break;if(!/^data(?:_(?:[0-9]|[1-8][0-9]|9[0-4]))?\.log$/.test(f.name)||f.size>2097152){errors.push(f.name);continue}bytes+=f.size;if(bytes>16777216){fatal='The selected MCU files exceed the 16 MiB import limit.';break}let result=parseMcu(await f.text(),f.name);rows=rows.concat(result.rows);skip+=result.skip;if(rows.length>50000)fatal='The MCU import exceeds 50,000 records.'}S.sel.mcu=-1;if(fatal){S.mcuHint='本次导入未应用：'+fatal}else{S.mcu=rows;S.mcuHint='读入 '+rows.length+' 行，跳过无法解析的 '+skip+' 行。'+(errors.length?' 未读入文件：'+errors.join('、')+'。':'')+(!rows.length?'本次未找到完整记录，未保留上次结果。':'')+' 时间沿用 MCU 写入值，固件未记录时区、CO 或状态。';}draw()});return}
else if(id==='export-mcu'||id==='export-local'){let local=id==='export-local';exportAs(local?'导出本机历史':'导出 MCU 日志',local?'local-history.csv':'mcu-history.csv','.csv',()=>csv(local?[localCsvHead,...[...S.history].reverse()]:[mcuCsvHead,...S.mcu]),null,'CSV (*.csv)');return}
else if(id==='cfg-read'){deviceRead();return}else if(id==='cfg-write'){if(S.cfg.businessEthernetPosition)deviceWrite(S.cfg);return}else if(id==='cfg-default'){dialog('恢复默认',quiet('将整组配置恢复为默认值？'),'是',()=>deviceWrite(DEFS));return}
else if(id==='cfg-load'){pick('.json,.wdcfg.json',false,async files=>{let f=files[0],o,err='';try{if(!f.size||f.size>4096)throw Error();o=JSON.parse(await f.text());if(typeof o!=='object'||!o||Array.isArray(o))throw Error();err=validCfg(o)}catch{err='配置文件为空、过大或格式无效。'}if(err){warning('载入失败',err);return}S.cfg=clone(o);S.cfgShown=true;S.draftStatus='已载入整组配置，未写入设备。';draw()});return}
else if(id==='cfg-save'){if(!S.cfgShown)return;let err=validCfg(S.cfg);if(err){warning('保存失败',err);return}let draft=clone(S.cfg);exportAs('保存本机配置草稿','config.wdcfg.json','.wdcfg.json',()=>JSON.stringify(draft,null,4)+'\n',()=>S.draftStatus='已保存本机草稿，未写入设备。','Widetemp 草稿 (*.wdcfg.json)');return}
else if(id==='save-units'){let err;for(let [i,it] of S.editUnits.entries())if(it.pick==='自定义标签'&&(err=customError(i,it.custom))){S.note.units=unitNames[i]+'：'+err;draw('custom-'+i);return}if(persist('units',clone(S.editUnits),'无法保存探测器读数单位。'))S.note.units='已保存。读数标签已更新，数值不变。'}
else if(id==='save-net'){let err=validNetwork(S.net);if(err)S.note.net=err;else if(persist('net',{...S.net,allowedIPs:[...new Set(S.net.allowedIPs.trim().split(/[,，\s]+/))].join(', ')},'无法保存本机通信设置。'))S.note.net='已保存。重新打开上位机后生效，控制器不受影响。'}
else if(id==='save-target'){let a=S.target.trim(),first=+a.split('.')[0],old=pref.target;if(!ip(a)||first===0||first>=224)S.note.target='请输入有效的 IPv4 单播地址。';else if(persist('target',a,'无法保存维护目标 IP。')){S.target=a;S.note.target='已保存。Modbus 请断开并重新连接；设备配置需先读取新设备。进行中的操作不切换。';if(old!==a){if(S.mb==='off'&&S.mbTarget!==a){S.samples=[];S.detState='等待读取探测器';S.mbTarget=''}S.cfgRead='';S.cfgStatus='维护目标 IP 已更改。请先读取新设备，再写入配置。';if(!S.busy){S.files=[];S.logTarget='';S.downloads=[]}}}}
else return;draw(id)}
document.addEventListener('click',ev=>{const b=ev.target.closest('button');if(b&&!b.disabled){if(b.dataset.step){const f=$(b.dataset.for);if(+b.dataset.step>0)f.stepUp();else f.stepDown();f.dispatchEvent(new Event('input',{bubbles:true}));f.dispatchEvent(new Event('change',{bubbles:true}));return}press(b.id);return}const tr=ev.target.closest('tr[data-row]');if(tr){S.sel[S.ht]=+tr.dataset.row;document.querySelectorAll('tr[data-row]').forEach(t=>t.setAttribute('aria-selected',String(t===tr)))}})
function boundedInput(t){return t?.matches('input[type=number]')&&t.closest('.spin')}
document.addEventListener('focusin',ev=>{const t=ev.target;if(boundedInput(t)&&t.value&&t.validity.valid)t.dataset.lastValid=t.value});
document.addEventListener('change',ev=>{const t=ev.target;if(boundedInput(t)&&(!t.validity.valid||!t.value))t.value=t.dataset.lastValid??t.defaultValue},true);
document.addEventListener('focusout',ev=>{const t=ev.target;if(boundedInput(t)&&(!t.validity.valid||!t.value)){t.value=t.dataset.lastValid??t.defaultValue;t.dispatchEvent(new Event('input',{bubbles:true}))}});
document.addEventListener('input',ev=>{const t=ev.target,id=t.id,v=t.value;if(boundedInput(t)){if(!v||!t.validity.valid||!Number.isInteger(t.valueAsNumber))return;t.dataset.lastValid=v;
 t.closest('.spin').querySelectorAll('button').forEach(b=>b.disabled=+b.dataset.step>0?t.valueAsNumber>=Number(t.max):t.valueAsNumber<=Number(t.min))}
 if(id.startsWith('net-'))S.net[id.slice(4)]=t.type==='number'?t.valueAsNumber:v;else if(id.startsWith('custom-'))S.editUnits[+id.slice(7)].custom=v;else if(id.startsWith('cfg-')&&Object.hasOwn(RANGES,id.slice(4)))S.cfg[id.slice(4)]=t.valueAsNumber;else if(['etherIp','target','transferLog'].includes(id))S[id]=v;else if(['temp','port'].includes(id))S[id]=t.valueAsNumber})
document.addEventListener('change',ev=>{const t=ev.target,id=t.id,v=t.value;if(id==='theme'){persist('theme',v,'无法保存主题，仍使用原设置。');chrome()}else if(id==='count'){const n=Math.max(1,Math.min(32,+v||1));persist('count',n,'无法保存探测器数量，仍使用原设置。');draw(id)}else if(id.startsWith('unit-')){const j=+id.slice(5);S.editUnits[j].pick=v;$('wrap-custom-'+j).hidden=v!=='自定义标签'}else if(id==='cfg-position'){S.cfg.businessEthernetPosition=v;S.draftStatus='本机草稿未保存。';draw(id)}else if(id.startsWith('fire-')&&t.type==='checkbox')S.fire[+id.slice(5)]=t.checked;else if(id==='h-slot'||id==='h-field'){S.filters[S.ht][id==='h-slot'?0:1]=+v;draw(id)}else if(['cab','slot','metric','progType'].includes(id)){S[id]=+v;draw(id)}else if(id==='bmsIp')S.bmsIp=v})
document.addEventListener('keydown',ev=>{let navb=ev.target.closest('[data-nav]'),r=ev.target.closest('tr[data-row]');if(navb&&['ArrowUp','ArrowDown','Home','End'].includes(ev.key)){ev.preventDefault();let i=pages.findIndex(p=>p[0]===navb.dataset.nav),j=ev.key==='Home'?0:ev.key==='End'?8:Math.max(0,Math.min(8,i+(ev.key==='ArrowDown'?1:-1)));nav(pages[j][0])}else if(r&&['Enter',' ','ArrowUp','ArrowDown'].includes(ev.key)){ev.preventDefault();let d=ev.key==='ArrowUp'?-1:ev.key==='ArrowDown'?1:0;let t=document.querySelector('tr[data-row="'+(+r.dataset.row+d)+'"]')||r;t.click();t.focus()}})
let narrow=innerWidth<1008;onresize=()=>{let n=innerWidth<1008;if(n!==narrow){S.compact=n;narrow=n;chrome()}};matchMedia('(prefers-color-scheme: dark)').addEventListener('change',chrome);
setInterval(()=>{S.clock=stamp();if($('clock'))$('clock').textContent=S.clock;if(S.tx){S.flip=!S.flip;S.txDetail=S.flip?'发送温度: 原始值='+S.temp+', 柜号='+S.cab:'发送时间: '+stamp();if($('tx-detail'))$('tx-detail').textContent=S.txDetail}if(S.periodic){S.fireStatus='报文已发送';if($('fire-status'))$('fire-status').textContent=S.fireStatus}if(S.mb==='on'){sample();if(current()==='modbus'||current()==='history'&&S.ht==='local')fresh()}},1000);
draw();
