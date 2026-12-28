'use strict';
const screens={maintenance,modbus,transfer,canMenu,gateway,rx,tx,settings};
const current=()=>S.page==='maintenance'?S.maint:S.page==='can'?(S.canSub==='menu'?'canMenu':S.canSub):S.page;
function draw(focus=''){const main=$('content'),y=main.scrollTop,active=focus||document.activeElement?.id||'';chrome();main.innerHTML=screens[current()]();main.dataset.page=current();main.classList.toggle('qt-scroll',main.scrollHeight>main.clientHeight+1);main.scrollTop=y;if(current()==='modbus')scheduleFit();if(active&&$(active)&&!$(active).disabled)$(active).focus({preventScroll:true});}
function fresh(){if($('dlg').open)return;if(current()==='modbus')updateLiveView();else if(!document.activeElement?.matches('input,select,textarea'))draw()}
function nav(id){S.page=id;draw('nav-'+id);$('content').scrollTop=0}
let cb=null,onCancel=null;
function dialog(t,html,ok,fn,cancel='取消',initialCancel=true){const d=$('dlg');if(d.open)d.close();onCancel=null;$('dlgtitle').textContent=t;$('dlgbody').innerHTML=html;$('dlgactions').innerHTML=(cancel?btn('dlg-cancel',cancel):'')+btn('dlg-ok',ok);cb=fn;d.showModal();(initialCancel&&cancel?$('dlg-cancel'):$('dlg-ok')).focus()}
function warning(t,m){dialog(t,quiet(m),'确定',()=>{},'',false)}
function pick(accept,multi,fn){let f=document.createElement('input');f.type='file';f.accept=accept;f.multiple=multi;f.id='file-picker';$('io').replaceChildren(f);f.addEventListener('change',async()=>{try{let files=[...f.files];if(files.length)await fn(files)}catch(err){warning('读取失败',String(err.message||err))}},{once:true});f.click()}
function download(name,body,type){let a=document.createElement('a'),url=URL.createObjectURL(new Blob([body],{type}));a.href=url;a.download=name;document.body.append(a);a.click();a.remove();setTimeout(()=>URL.revokeObjectURL(url),3000)}
function exportAs(t,defaultName,ext,make,done,format){dialog(t,field('文件名','filename',inp('filename',defaultName,0))+'<p class="quiet">'+e(format)+'</p>','保存',()=>{let name=($('filename')?.value||'').trim().split(/[\\/]/).at(-1);if(!name)return;if(!name.toLowerCase().endsWith(ext))name+=ext;const go=()=>{download(name,make(),ext==='.csv'?'text/csv;charset=utf-8':'application/json');S.names.add(name);done?.();draw()};if(S.names.has(name)){setTimeout(()=>dialog(t,quiet(name+' 已存在。要覆盖这个'+(ext==='.csv'?' CSV':'')+'文件吗？'),'覆盖',go),0)}else go()},'取消',false);$('filename').focus();$('filename').select()}
function persist(k,value,error){const updated={...pref,[k]:value};if(!save('preferences',updated)){S.note[k]=error;return false}pref[k]=value;return true}
function stopCanActivity(reason=''){
 S.rx=false;S.rxReady=false;S.rxStatus=reason||'■ 尚未开始监听';S.rxTone=reason?'danger':'quiet';
 S.tx=false;S.tempLevel=0;S.txStatus='■ 已停止发送';S.txDetail='';
}
function saveCanPrefs(){
 persist('can',{index:S.canIndex,can0:{...S.canConfigs[0]},can1:{...S.canConfigs[1]}},'本机参数未保存。');
}
function openChannelDialog(mask){
 if(!S.canOpen)return;
 const base=mask===2?S.canConfigs[1]:S.canConfigs[0];
 const titleText=mask===3?'启动全部通道':'启动 CAN'+(mask-1);
 const html=field('波特率','dlg-can-rate',sel('dlg-can-rate',CAN_RATES.map(r=>[r,r+' kbit/s']),base.rate,0))+
  field('工作模式','dlg-can-mode',sel('dlg-can-mode',[[0,'正常'],[1,'只听']],base.listenOnly?1:0,0));
 dialog(titleText,html,'确认',()=>{
  const rate=Number($('dlg-can-rate')?.value)||250;
  const listenOnly=$('dlg-can-mode')?.value==='1';
  const prevRoute=S.canSelected;
  const wasRunning=S.canRunning;
  const added=mask&~wasRunning;
  for(let ch=0;ch<2;ch++)if(added&(1<<ch))S.canConfigs[ch]={rate,listenOnly};
  S.canRunning=wasRunning|added;
  if(!wasRunning)S.canSelected=(S.canRunning&1)?0:1;
  else if(!(S.canRunning&(1<<prevRoute)))S.canSelected=(S.canRunning&1)?0:1;
  if(!canWritable()){S.tx=false;S.tempLevel=0;S.txStatus='■ 未开始发送';S.txDetail='';}
  S.canError='';
  saveCanPrefs();
  draw();
 },'取消',false);
}
function ioLog(t){S.transferLog+=(S.transferLog?'\n':'')+t}
function xfer(kind){
 if(S.busy)return;
 if(kind==='put'&&!S.payload){
  S.uploadError='请先选择 .rbl 固件文件。';
  S.result='';
  ioLog('请先点击“选择固件”选择 .rbl 文件。');
  draw('pick-rbl');
  return;
 }
 if(kind==='get'&&(!S.files.length||S.logTarget!==pref.target)){
  ioLog('请先点击“选择日志列表”并选择文件。');
  draw();
  return;
 }
 let token=++S.transferToken,items=kind==='get'?[...S.files]:[S.payload.name];
 S.busy=true;S.progress=0;S.progressStarted=true;S.uploadError='';S.result='';S.downloads=[];
 ioLog(kind==='get'?'开始下载(1/'+items.length+'): log/'+items[0]+' -> '+items[0]:'开始上传: '+items[0]+' -> '+(S.progType?'download':'factory')+'/'+items[0]);
 draw();
 let timer=setInterval(()=>{
  if(token!==S.transferToken){clearInterval(timer);return}
  S.progress=Math.min(100,S.progress+20);
  if(FIX==='transfer-error'&&S.progress===40){clearInterval(timer);S.busy=false;S.result='传输失败：请检查网络、服务器、文件路径或权限';expireTransferTip();if(current()==='transfer')fresh();return}
  if(S.progress===100){clearInterval(timer);S.busy=false;S.result=kind==='put'?(S.progType?'应用程序':'出厂备份')+' 传输完成':'日志下载完成，共'+items.length+'个，保存到：浏览器下载目录';ioLog(S.result);expireTransferTip();if(kind==='get'){S.downloads=items;for(const [i,name] of items.entries())download(name,FIXLOG(i),'text/plain')}}
  if(current()==='transfer')fresh();
 },160);
}
function clearMb(t='已断开'){
 ++S.mbEpoch;S.mb='off';S.mbStatus=t;S.detState='连接已断开';invalidateConfig();gapAtDisconnect();
 if(S.mbTarget!==pref.target){S.samples=[];S.detState='等待读取探测器'}
 S.ticks=0;
}
function sample(){
 ++S.ticks;if(FIX==='legacy'){S.detState='当前固件未提供探测器数据';return}
 S.detState='快照时间（'+stamp().slice(-8)+'）';
 for(let i=0;i<8;i++)S.samples[i]=decodeView(S.samples[i],frame(i,S.ticks));
 if(FIX==='reconnect'&&!S.simulatedLoss&&S.ticks===2){S.simulatedLoss=true;retryDemo(S.mbEpoch)}
}
S.mbEpoch=0;
function mbConnect(){
 const token=++S.mbEpoch;S.simulatedLoss=false;S.mb='connecting';S.detState='等待读取探测器';
 S.samples=[];S.mbStatus='连接中';S.mbTarget=pref.target;draw('mb-disconnect');
 setTimeout(()=>{
  if(S.mbEpoch!==token)return;
  if(FIX==='timeout'||S.mbTarget.endsWith('.254')){clearMb('连接超时，请重试');if(current()==='modbus')draw('mb-connect')}
  else{S.mb='on';S.mbStatus='在线';sample();if(current()==='modbus')fresh()}
 },320);
}
function expireTransferTip(){
 const t=S.transferToken;setTimeout(()=>{if(t===S.transferToken&&!S.busy){S.result='';if(current()==='transfer')fresh()}},5000);
}
function pickLogs(){
 const t=++S.transferToken;
 S.files=[];S.logTarget=pref.target;S.progress=0;S.progressStarted=true;S.busy=true;S.result='';ioLog('开始下载：log/index.txt -> index.txt (索引文件)');draw();
 setTimeout(()=>{
  if(t!==S.transferToken)return;S.busy=false;S.progress=100;
  if(FIX==='index-empty'){S.result='index.txt 解析后没有任何合法日志文件名';expireTransferTip();fresh();return}
  const names=['data.log',...ar(95,i=>'data_'+i+'.log')];
  dialog('选择要下载的日志（可多选）','<div class="logchoices">'+names.map(n=>'<label><input type="checkbox" name="pick-log" value="'+e(n)+'"> '+e(n)+'</label>').join('')+'</div>','确定',()=>{
   S.files=[...document.querySelectorAll('[name=pick-log]:checked')].map(c=>c.value);
   ioLog(S.files.length?'已选择日志：'+S.files.join(', '):'未选择任何日志文件');
   if(S.files.length){S.result='索引读取完成，请点击“下载选中日志”开始';expireTransferTip()}draw();
  });
  onCancel=()=>{ioLog('未选择任何日志文件');draw()};draw();
 },240);
}
$('dlg').addEventListener('cancel',()=>{const rejected=onCancel;onCancel=null;cb=null;rejected?.()});
function updatePresets(config=DEFS){
 const {temperatureWarning:warning,temperatureAlarm:alarm}=config;
 if(S.temps[1]===warning&&S.temps[2]===alarm)return;
 S.temps=[25,warning,alarm];++S.tempRevision;
 if(S.tx&&S.tempLevel!==0){S.tx=false;S.txStatus='■ 已停止发送';S.txDetail=''}
 if(current()==='tx')updateLiveView();
}
function invalidateConfig(){
 updatePresets();
 ++S.cfgEpoch;S.cfgRead='';S.cfgBusy=false;S.cfgStatus='请重新读取设备。';
}
function deviceRead(){
 if(S.mb!=='on'||S.mbTarget!==pref.target||S.cfgBusy)return;
 const target=S.mbTarget;
 const epoch=S.mbEpoch,request=++S.cfgEpoch;
 S.draftStatus='';S.cfgBusy=true;S.cfgStatus='正在读取设备…';draw();
 setTimeout(()=>{
  if(epoch!==S.mbEpoch||request!==S.cfgEpoch)return;
  S.cfgBusy=false;
  if(FIX==='legacy'||FIX==='config-invalid'){S.cfgRead='';S.cfgShown=false;S.cfgStatus=FIX==='legacy'?'此固件不支持整组配置。':'设备原有配置缺失或无效。请先核对设备配置，禁止写入。'}
  else if(S.mb!=='on'||target!==S.mbTarget||target.endsWith('.254')){S.cfgRead='';S.cfgStatus='读取失败，请检查维护连接后重试。'}
  else{S.cfgRead=target;S.cfgShown=true;S.cfg=clone(S.devices[target]||DEFS);S.cfgStatus='已读取当前整组配置，尚未验证是否已保存。';}
  updatePresets(S.cfgRead?S.cfg:DEFS);
  if(current()==='modbus')fresh();
 },280);
}
function deviceWrite(value){
 if(S.mb!=='on'||S.mbTarget!==pref.target||!S.cfgRead||S.cfgRead!==S.mbTarget||S.cfgBusy)return;
 if(validCfg(value)){warning('配置无效','二级温度阈值必须高于一级。');return}
 const dest=S.cfgRead,copy=clone(value);
 if(copy.version===2&&S.devices[dest]?.version===3){
  copy.version=3;copy.detectorCount=S.devices[dest].detectorCount;
 }
 const epoch=S.mbEpoch,request=++S.cfgEpoch;
 S.draftStatus='';S.cfgBusy=true;S.cfgStatus='正在写入，等待设备确认…';draw();
 setTimeout(()=>{
  if(epoch!==S.mbEpoch||request!==S.cfgEpoch)return;
  S.cfgBusy=false;
  if(FIX==='config-busy'||FIX==='config-write-rejected'){S.cfgRead='';S.cfgShown=false;S.cfgStatus=FIX==='config-busy'?'设备忙，请读取后再操作。':'设备拒绝写入或未能确认持久化，请重新读取。'}
  else if(S.mb!=='on'||dest!==S.mbTarget||dest.endsWith('.254')){S.cfgRead='';S.cfgStatus='写入结果未知，设备可能已保存。请先读取设备，勿直接重写。'}
  else{S.devices[dest]=copy;S.cfg=clone(copy);S.cfgStatus='整组配置已保存并读回确认。'}
  updatePresets(S.cfgRead?S.cfg:DEFS);
  if(current()==='modbus')fresh();
 },280);
}
function press(id){
 if(id==='dlg-cancel'){$('dlg').close();cb=null;const f=onCancel;onCancel=null;f?.();return}
 if(id==='dlg-ok'){let fn=cb;cb=null;$('dlg').close();fn?.();return}
 if(id==='fold'){S.compact=!S.compact;draw(id);return}
 if(id.startsWith('nav-')){nav(id.slice(4));return}
 if(id==='enter-modbus'||id==='enter-transfer'){S.maint=id.slice(6);draw('maint-back');$('content').scrollTop=0;return}
 if(id==='maint-back'){let before=S.maint;S.maint='maintenance';draw('enter-'+before);$('content').scrollTop=0;return}
 if(id==='enter-gateway'||id==='enter-rx'||id==='enter-tx'){S.canSub=id.slice(6);draw('can-back');$('content').scrollTop=0;return}
 if(id==='can-back'){let before=S.canSub;S.canSub='menu';draw('enter-'+before);$('content').scrollTop=0;return}
 if(id==='can-device'){
  if(S.canOpen){S.canOpen=false;S.canRunning=0;S.canError='';stopCanActivity();}
  else{S.canOpen=true;S.canError='';saveCanPrefs();}
  draw('can-device');return;
 }
 if(id==='can-start-all'){openChannelDialog(3);return}
 if(id==='can-start-0'){openChannelDialog(1);return}
 if(id==='can-start-1'){openChannelDialog(2);return}
 if(id==='can-stop-all'||id==='can-stop-0'||id==='can-stop-1'){
  const stopMask=id==='can-stop-all'?3:(id==='can-stop-0'?1:2);
  if(stopMask&(1<<S.canSelected))stopCanActivity();
  S.canRunning&=~stopMask;
  if(S.canRunning&&!(S.canRunning&(1<<S.canSelected)))S.canSelected=(S.canRunning&1)?0:1;
  draw(id);return;
 }
 if(id==='rx-start'){
  if(S.rx){
   S.rx=false;S.rxReady=false;S.rxStatus='■ 已停止监听';S.rxTone='quiet';
  }else if(!canReady()){
   S.rx=false;S.rxReady=false;S.rxStatus='▲ 请先在 CAN 网关打开通道';S.rxTone='danger';
  }else{
   const token=++S.rxEpoch;
   S.rx=true;S.rxReady=false;S.rxStatus='■ 监听中，等待 CAN 数据';S.rxTone='quiet';
   setTimeout(()=>{if(token!==S.rxEpoch||!S.rx||!canReady())return;S.rxReady=true;S.rxStatus='● 已接收 CAN 数据';S.rxTone='good';if(current()==='rx')fresh()},320);
  }
 }
 else if(['tx-level-0','tx-level-1','tx-level-2'].includes(id)&&!S.tx){S.tempLevel=Number(id.at(-1))}
 else if(id==='tx-start'){
  if(!canWritable()||S.tx)return;
  const temp=selectedTemperature(),revision=S.tempRevision;
  if(temp===null)return;
  dialog('开始发送 '+temp+' ℃？',quiet('仅限隔离台架。将持续发送温度并校时。设备阈值可配置，可能触发真实火警和喷放。'),'开始发送',()=>{
   if(!canWritable()||revision!==S.tempRevision||temp!==selectedTemperature())return;
   S.tx=true;S.txStatus='● 正在发送';S.txDetail='';S.flip=false;draw('tx-stop');
  });
  return;
 }
 else if(id==='tx-stop'){S.tx=false;S.txStatus='■ 已停止发送';S.txDetail='';S.flip=false}
 else if(id==='mb-connect'){mbConnect();return}
 else if(id==='mb-disconnect'){clearMb();draw('mb-connect');return}
 else if(id==='mb-restart'){const dest=S.mbTarget;dialog('确认重启',quiet('重启会暂时中断设备通信。确认重启 '+dest+'？'),'重启',()=>{if(S.mb==='on'&&S.mbTarget===dest&&dest===pref.target)clearMb('重启已受理，请重连');draw('mb-connect')});return}
 else if(id==='mb-factory'){const dest=S.mbTarget;dialog('确认恢复出厂固件',quiet('恢复出厂固件会重启设备，并由 Bootloader 用 factory 分区中的固件替换当前应用固件。确认恢复 '+dest+'？'),'恢复出厂固件',()=>{if(S.mb==='on'&&S.mbTarget===dest&&dest===pref.target)clearMb('恢复已受理，请重连');draw('mb-connect')});return}
 else if(id==='pick-rbl'){pick('.rbl',false,files=>{S.payload=files[0];S.uploadError='';draw()});return}
 else if(id==='pick-logs'){pickLogs();return}
 else if(id==='download-logs'||id==='upload'){xfer(id==='upload'?'put':'get');return}
 else if(id==='stop-transfer'){S.transferToken++;S.busy=false;S.progress=0;S.progressStarted=true;S.files=[];S.logTarget='';S.downloads=[];S.result='■ 已取消传输';ioLog(S.result);expireTransferTip()}
 else if(id==='clear-transfer'){S.transferLog=''}
 else if(id.startsWith('save-log-')){let n=+id.slice(9);download(S.downloads[n],FIXLOG(n),'text/plain');return}
 else if(id==='cfg-read'){deviceRead();return}
 else if(id==='cfg-write'){
  const before=S.devices[S.mbTarget]?.detectorCount??8;
  if(S.cfg.detectorCount<before)dialog('确认写入设备配置',quiet('安装探测器数量：'+before+' → '+S.cfg.detectorCount+'。范围外的地址将停止监测。'),'确认写入',()=>deviceWrite(S.cfg));
  else deviceWrite(S.cfg);
  return
 }
 else if(id==='cfg-default'){dialog('恢复默认',quiet('将整组配置恢复为默认值？'),'是',()=>deviceWrite(DEFS));return}
 else if(id==='cfg-load'){pick('.json,.wdcfg.json',false,async files=>{let f=files[0],o,err='';try{if(!f.size||f.size>4096)throw Error();o=importConfig(JSON.parse(await f.text()));if(typeof o!=='object'||!o||Array.isArray(o))throw Error();err=validCfg(o)}catch{err='配置文件为空、过大或格式无效。'}if(err){warning('导入失败',err);return}S.cfg=clone(o);S.cfgShown=true;S.draftStatus='已导入配置，未写入设备。';draw()});return}
 else if(id==='cfg-save'){if(!S.cfgShown)return;let err=validCfg(S.cfg);if(err){warning('保存失败',err);return}let draft=clone(S.cfg);exportAs('导出配置','config.wdcfg.json','.wdcfg.json',()=>JSON.stringify(draft,null,4)+'\n',()=>S.draftStatus='配置已导出。','Widetemp 配置 (*.wdcfg.json)');return}
 else if(id==='reset-settings'){
  S.editTheme=defaults.theme;S.target=defaults.target;S.net={...defaults.net};S.editUnits=clone(defaults.units);
  S.note.settings=settingsMatch(pref)?'':'已恢复为默认设置，点击「保存设置」即可保存生效。';S.note.settingsTone='';
  draw('save-settings');return;
 }
 else if(id==='save-settings'){
  const a=S.target.trim(),first=+a.split('.')[0],old=pref.target;
  if(!ip(a)||first===0||first>=224){S.note.settings='⚠ 请输入有效的 IPv4 单播地址。';S.note.settingsTone='danger';draw('target');return}
  const netErr=validNetwork(S.net);
  if(netErr){S.note.settings='⚠ '+netErr;S.note.settingsTone='danger';draw('net-canTimeoutSec');return}
  let uErr;for(let [i,it] of S.editUnits.entries())if(it.pick==='自定义标签'&&(uErr=customError(i,it.custom))){S.note.settings='⚠ '+unitNames[i]+'：'+uErr;S.note.settingsTone='danger';draw('custom-'+i);return}
  const updated={...pref,target:a,net:{...S.net},units:clone(S.editUnits),theme:S.editTheme};
  if(!save('preferences',updated)){
   S.note.settings='⚠ 无法保存设置。'+(S.editTheme!==pref.theme?'当前主题仅供预览，更改尚未保存。':'原设置未更改。')+'请检查浏览器存储权限和可用空间后重试。';
   S.note.settingsTone='danger';draw(id);return
  }
  Object.assign(pref,updated);
  S.target=a;
  if(old!==a){if(S.mb==='off'&&S.mbTarget!==a){S.samples=[];S.detState='等待读取探测器';S.mbTarget=''}invalidateConfig();S.cfgStatus='维护目标 IP 已更改。请先读取新设备，再写入配置。';if(!S.busy){S.files=[];S.logTarget='';S.downloads=[]}}
  S.note.settings=old!==a?'已保存，所有设置已生效。重连 Modbus 后将使用新目标 IP，配置前请先读取新设备；进行中的操作仍用旧目标。':'已保存，所有设置已生效。';
  S.note.settingsTone='ok';
 }
 else return;
 draw(id)
}
document.addEventListener('click',ev=>{const b=ev.target.closest('button');if(b&&!b.disabled){if(b.dataset.step){const f=$(b.dataset.for);if(+b.dataset.step>0)f.stepUp();else f.stepDown();f.dispatchEvent(new Event('input',{bubbles:true}));f.dispatchEvent(new Event('change',{bubbles:true}));return}press(b.id);return}})
function boundedInput(t){return t?.matches('input[type=number]')&&t.closest('.spin')}
document.addEventListener('focusin',ev=>{const t=ev.target;if(boundedInput(t)&&t.value&&t.validity.valid)t.dataset.lastValid=t.value});
document.addEventListener('change',ev=>{const t=ev.target;if(boundedInput(t)&&(!t.validity.valid||!t.value))t.value=t.dataset.lastValid??t.defaultValue},true);
document.addEventListener('focusout',ev=>{const t=ev.target;if(boundedInput(t)&&(!t.validity.valid||!t.value)){t.value=t.dataset.lastValid??t.defaultValue;t.dispatchEvent(new Event('input',{bubbles:true}))}});
document.addEventListener('input',ev=>{const t=ev.target,id=t.id,v=t.value;if(boundedInput(t)){if(!v||!t.validity.valid||!Number.isInteger(t.valueAsNumber))return;t.dataset.lastValid=v;
 t.closest('.spin').querySelectorAll('button').forEach(b=>b.disabled=+b.dataset.step>0?t.valueAsNumber>=Number(t.max):t.valueAsNumber<=Number(t.min))}
 if(id==='tx-temp'&&!S.tx){
  S.tempLevel=-1;S.manualTemp=v;
  for(let i=0;i<3;i++){
   const b=$('tx-level-'+i);
   b.classList.remove('primary');b.setAttribute('aria-pressed','false');
  }
  $('tx-start').disabled=!canWritable()||selectedTemperature()===null;
 }
 else if(id.startsWith('net-')){S.net[id.slice(4)]=t.type==='number'?t.valueAsNumber:v;settingsDraftChanged()}
 else if(id.startsWith('custom-')){S.editUnits[+id.slice(7)].custom=v;settingsDraftChanged()}
 else if(id.startsWith('cfg-')&&Object.hasOwn(RANGES,id.slice(4))){S.cfg[id.slice(4)]=t.valueAsNumber;if(id==='cfg-detectorCount')S.cfg.version=3;S.draftStatus='配置已修改，未导出。';const message=$('cfg-draft-status');if(message){message.hidden=false;message.textContent=S.draftStatus}}else if(['target','transferLog'].includes(id)){S[id]=v;if(id==='target')settingsDraftChanged();}})
document.addEventListener('change',ev=>{
 const t=ev.target,id=t.id,v=t.value;
 if(id==='theme'){S.editTheme=v;settingsDraftChanged();draw(id)}
 else if(id==='can-index'){S.canIndex=Number(v)||0;saveCanPrefs()}
 else if(t.name==='canRoute'){const ch=Number(v);if((S.canRunning&(1<<ch))&&ch!==S.canSelected){stopCanActivity();S.canSelected=ch;draw(id)}}
 else if(id.startsWith('unit-')){const j=+id.slice(5);S.editUnits[j].pick=v;$('wrap-custom-'+j).hidden=v!=='自定义标签';settingsDraftChanged()}
 else if(id==='progType'){S[id]=+v;draw(id)}
});
document.addEventListener('keydown',ev=>{let navb=ev.target.closest('[data-nav]');if(navb&&['ArrowUp','ArrowDown','Home','End'].includes(ev.key)){ev.preventDefault();let last=pages.length-1,i=pages.findIndex(p=>p[0]===navb.dataset.nav),j=ev.key==='Home'?0:ev.key==='End'?last:Math.max(0,Math.min(last,i+(ev.key==='ArrowDown'?1:-1)));nav(pages[j][0])}})
let narrow=innerWidth<1008;onresize=()=>{let n=innerWidth<1008;if(n!==narrow){S.compact=n;narrow=n;chrome()}};matchMedia('(prefers-color-scheme: dark)').addEventListener('change',chrome);
setInterval(()=>{S.clock=stamp();if($('clock'))$('clock').textContent=S.clock;if(S.tx){S.flip=!S.flip;S.txDetail=S.flip?'发送温度：'+selectedTemperature()+' ℃':'发送时间：'+stamp();if($('tx-detail'))$('tx-detail').textContent=S.txDetail}if(S.mb==='on'){sample();if(current()==='modbus')fresh()}},1000);
draw();
