const glyphPaths=["M3.25 8.2C3.25 5.8 7.15 4.25 12 4.25C16.85 4.25 20.75 5.8 20.75 8.2L20.75 12.5C20.75 14.35 19.3 15.65 16.85 16.48M7.15 16.48C4.7 15.65 3.25 14.35 3.25 12.5L3.25 8.2M3.4 8.55C7.8 6.1 16.2 6.1 20.6 8.55M7.05 14.7C9.7 13.1 14.3 13.1 16.95 14.7L16.4 17.14C16.1 18.6 14.37 19.75 12 19.75C9.63 19.75 7.9 18.6 7.6 17.14ZM9.9 13.84L10.27 15.98M14.1 13.84L13.73 15.98","M9.5 13L9.5 5.9C9.5 2.65 14.5 2.65 14.5 5.9L14.5 13C18.1 15.7 16.2 20.7 12 20.7C7.8 20.7 5.9 15.7 9.5 13M12 8.8L12 16.9","M3.4 7.2L15.6 7.2C19.6 7.2 18.7 2.22 15.1 4.4M3.4 12L18.7 12C22.8 12 21.7 17 18.15 15.15M3.4 17.1L11.5 17.1C15.4 17.1 14.55 22 11 20"];

function glyph(i){return i===3?'<b class="coicon" aria-hidden="true">CO</b>':'<svg class="glyph g'+i+'" aria-hidden="true" viewBox="0 0 24 24"><path d="'+glyphPaths[i]+'"/></svg>'}
function maintenance(){
 return title('设备维护')+
  [['modbus','设备连接','运行状态、版本信息、设备配置',7,39],['transfer','文件传输','程序上传、日志下载',4,40]]
   .map(([id,t,h,n,j])=>'<button type="button" class="menu" id="enter-'+id+'" title="'+h+'" aria-label="'+t+'" aria-description="'+h+'"'+q(j)+'>'+ico(n)+'<span class="menu-text"><b>'+t+'</b><small>'+h+'</small></span><i>›</i></button>').join('')
}
const back=n=>btn('maint-back','‹ 返回设备维护',n,false,'back','aria-label="返回设备维护菜单"');
function detector(n){
 const s=S.samples[n-1],link=s?.link||'未知',f=['温度故障','烟雾故障','一氧化碳故障'];
 return '<article id="detectorCard'+n+'" class="det '+(link==='离线'?'offline':link==='在线'?'online':'')+
  '"><div class="dethead">'+glyph(0)+'<b>探测器 '+d2(n)+'</b><span class="badge" title="'+
  (s?.off?'离线，已有读数不是实时数据':link==='在线'&&!s.valid?'在线，暂无有效帧':'')+'">'+link+'</span><span class="alarm">火警未知</span></div><div class="reading">'+
  ['温度','烟雾','一氧化碳'].map((l,i)=>'<div><div class="metriccap">'+glyph(i+1)+l+'</div><span class="datum"><strong>'+
  e(s?.values[i]!=null?s.values[i].toFixed(1):'—')+'</strong> <small '+(s?.values[i]==null?'hidden':'')+' title="'+e(unit(i)+'（仅显示；原始单位 '+PRESETS[i][0]+'）')+'">'+e(unit(i))+
  '</small></span><span class="fault">'+e(s?.faults[i]==null?'故障未知':s.faults[i]?f[i]:'')+'</span></div>').join('')+'</div></article>';
}
function deviceConfigCard(){
 const c=S.cfg,on=S.mb==='on'&&!S.cfgBusy,verified=on&&!!S.cfgRead&&S.cfgRead===S.mbTarget;
 const cfgFields=Object.entries(RANGES).map(([k,[a,b,l]],i)=>field(l,'cfg-'+k,spin('cfg-'+k,c[k],a,b,97+i,l,'减小'+l,'增大'+l,S.cfgBusy))).join('');
 return '<section class="card" id="cfg-section"><h2>设备配置</h2>'+
  '<div class="cfg-actions">'+
   '<div class="cfg-group">'+
    act(btn('cfg-read','读取',92,!on)+btn('cfg-write','写入',93,!verified)+btn('cfg-default','恢复默认',94,!verified))+
    '<p id="cfg-status" class="quiet">'+e(S.cfgStatus)+'</p>'+
   '</div>'+
   '<div class="cfg-group">'+
    act(btn('cfg-load','载入草稿',96,S.cfgBusy)+btn('cfg-save','保存草稿',95,S.cfgBusy||!S.cfgShown))+
    '<p id="cfg-draft-status" class="quiet">'+e(S.draftStatus)+'</p>'+
   '</div>'+
  '</div>'+
  (S.cfgShown?'<div class="cfg-full" id="cfg-fields">'+cfgFields+'</div>':'')+
 '</section>';
}
function modbus(){
 let on=S.mb==='on',capable=on&&FIX!=='legacy',busy=S.mb!=='off',same=S.mbTarget===pref.target,
  n=Math.min(pref.count,8);
 return back(41)+title('设备连接')+
  '<section class="card">'+
   '<div class="mb-head"><h2>连接</h2><span id="mb-state" class="pill-state">'+e(S.mbStatus)+'</span></div>'+
   '<div class="mb-summary-grid">'+
    kv(['连接目标','运行时间（秒）','板卡状态','板卡故障'],[busy&&!same?S.mbTarget+'（当前会话）。请断开后连接 '+pref.target+'，才能重启。':busy?pref.target:'—',on?S.ticks:'—',on?(FIX==='legacy'?'旧版固件不支持':'未报告报警或开阀'):'—',on?(FIX==='legacy'?'旧版固件不支持':'未报告故障'):'—'],true)+
    kv(['应用固件','Bootloader'],[on?(capable?'1.0.0':'固件未提供版本'):'未读取',on?(capable?'1.0.0':'未报告'):'未读取'],true)+
   '</div>'+
   act(btn('mb-connect','连接',42,busy,'primary')+btn('mb-disconnect','断开',43,!busy)+btn('mb-restart','重启',44,!capable||!same,'power','title="'+(capable&&same?'重启设备，需要确认':'当前没有可用的重启通道')+'"')+btn('mb-factory','恢复出厂固件',45,!capable||!same,'','title="'+(capable&&same?'恢复出厂固件并重启，需要确认':'当前没有可用的恢复出厂固件通道')+'"'))+
  '</section>'+
  deviceConfigCard()+
  '<section class="card det-panel">'+
   '<div class="det-summary"><h2>探测器数据</h2><span id="det-state" class="pill-state det-state">'+e(S.detState)+'</span></div>'+
   '<div class="detgrid">'+seq(n,i=>'<div class="det-slot">'+detector(i+1)+'</div>')+'</div>'+
  '</section>'
}
function transfer(){
 return back(50)+title('文件传输')+
  card('上传',
   field('程序类型','progType',sel('progType',[[1,'应用程序'],[0,'出厂备份']],S.progType,51,S.busy))+
   field('已选文件','pick-rbl','<span>'+e(S.payload?.name||'')+'</span>')+
   '<p id="upload-error" class="notice danger"'+(S.uploadError?'':' hidden')+'>'+e(S.uploadError)+'</p>'+
   act(btn('pick-rbl','选择固件',52,S.busy)+btn('upload','开始上传',53,S.busy))
  )+
  card('日志下载',
   quiet(S.files.length+' 个文件，保存到目录：浏览器下载目录')+
   act(btn('pick-logs','获取并选择日志',54,S.busy)+btn('download-logs','下载选中日志',55,S.busy))
  )+
  card('任务状态',
   row('<label class="progress-label" for="progress">传输进度</label><span class="qt-progress"><progress id="progress" max="100" value="'+S.progress+'"></progress><span aria-hidden="true">'+(S.progressStarted?S.progress+'%':'')+'</span></span>'+btn('stop-transfer','取消传输',57,!S.busy))+
   (S.result?quiet(S.result):'')
  )+
  card('传输日志',act(btn('clear-transfer','清空日志',56,false,'right'))+'<textarea id="transferLog" aria-label="传输日志"'+q(64)+'>'+e(S.transferLog)+'</textarea>'+S.downloads.map((name,i)=>btn('save-log-'+i,name)).join(' '))
}
const lhead=['时间 (UTC)','探测器','温度 (℃)','烟雾 (mg/m³)','CO (ppm)','状态码','状态说明'],mhead=['来源文件','行号','MCU 时间（无时区）',...ar(8,i=>['探测器 '+(i+1)+' 温度原值','探测器 '+(i+1)+' 烟雾原值']).flat(),'BMS 温度原值'];
function historyPage(){
 const live=S.ht==='live',local=S.ht==='local';
 const status='<p role="status" class="notice danger" id="history-recording-status"'+
  (S.historyError?'':' hidden')+'>'+e(S.historyError||'')+'</p>';
 const tabBar='<div role="tablist" class="tabs">'+[['live','实时曲线',85],['local','本机历史',84],['mcu','MCU 日志',83]].map(([k,t,qId])=>btn('ht-'+k,t,qId,false,'','role="tab" aria-selected="'+(S.ht===k)+'"')).join('')+'</div>';
 if(live){
  const metrics=['温度','烟雾','CO'].map((s,i)=>s+'（'+unit(i)+'）').concat('自报故障位码');
  return title('数据曲线')+status+tabBar+
   '<section class="history-pane">'+
    row('<label for="slot">探测器</label>'+sel('slot',ar(8,i=>[i+1,'探测器 '+(i+1)]),S.slot,47,false,'曲线探测器')+'<label for="metric">指标</label>'+sel('metric',metrics.map((t,i)=>[i,t]),S.metric,48,false,'曲线指标')+'<span class="quiet right">横轴：PC 接收时刻</span>')+
    drawTrend(livePoints(S.samples[S.slot-1]?.series||[],S.metric),'探测器 '+S.slot+' · '+metrics[S.metric],'暂无所选字段的有效数据','live')+
   '</section>';
 }
 const data=local?S.history:S.mcu,[n,j]=S.filters[S.ht];
 const names=local?unitNames.map((s,i)=>s+' ('+unit(i)+')'):['温度原值','烟雾原值','BMS 温度原值'];
 const points=historyPoints(local,n,j);
 const localHint=S.history.length?'显示最近 '+Math.min(S.history.length,1000)+' 行（上限 1000 行 · 自动保留 30 天 · 导出含全部）':'暂无记录 · 自动保留 30 天，最多显示 1000 行，导出含全部';
 const cap=(!local&&j===2)?names[j]:('探测器 '+n+' · '+names[j]);
 return title('数据曲线')+status+tabBar+
  '<section class="history-pane">'+
   quiet(local?localHint:S.mcuHint)+
   act(local?btn('refresh-history','刷新',73)+btn('export-local','导出 CSV…',74):btn('import-mcu','导入日志…',78)+btn('export-mcu','导出 CSV…',82,!data.length))+
   row('<label for="h-slot">探测器</label>'+sel('h-slot',ar(8,i=>[i+1,'探测器 '+(i+1)]),n,local?75:79,!local&&j===2,'曲线探测器')+'<label for="h-field">指标</label>'+sel('h-field',names.map((t,i)=>[i,t]),j,local?76:80,false,'曲线指标'))+
   drawTrend(points,cap,'暂无所选指标的记录',local?'utc':'mcu')+
   table(local?lhead:mhead,local?data.slice(0,1000):data,'history-table',S.sel[S.ht])+
  '</section>';
}
