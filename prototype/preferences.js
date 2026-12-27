const APPVER='0.1.0',unitNames=['温度','烟雾','CO'];
function settingsMatch(saved){
 return S.editTheme===saved.theme &&
  S.target.trim()===saved.target &&
  Number(S.net.canTimeoutSec)===saved.net.canTimeoutSec &&
  Number(S.editCount)===saved.count &&
  S.editUnits.every((u,i)=>u.pick===saved.units[i].pick &&
   (u.pick!=='自定义标签'||u.custom===saved.units[i].custom));
}
function settingsDraftChanged(){
 S.note.settings=S.editTheme!==pref.theme?'有未保存的更改。当前主题仅供预览，点击「保存设置」后保留。':
  settingsMatch(pref)?'':'有未保存的更改。点击「保存设置」后生效。';
 S.note.settingsTone='';
 const msg=$('settings-message');
 msg.className='notice';
 msg.textContent=S.note.settings;
 msg.hidden=!S.note.settings;
 $('reset-settings').disabled=settingsMatch(defaults);
}
function settings(){
 const general=card('常规与通信',
  field('主题','theme',sel('theme',['浅色','深色','跟随系统'],S.editTheme,111))+
  field('控制器维护口 IP','target',inp('target',S.target,128))+
  field('CAN 离线超时（秒）','net-canTimeoutSec',spin('net-canTimeoutSec',S.net.canTimeoutSec,1,86400,123,'CAN 离线超时（秒）'))
 );
 const detector=card('探测器显示',
  field('本机显示数量','count',spin('count',S.editCount,1,8,112,'本机显示数量','减少探测器显示数量','增加探测器显示数量'))+
  PRESETS.map((common,i)=>field(unitNames[i]+'单位','unit-'+i,
   '<div class="unit-control">'+sel('unit-'+i,[...common,'自定义标签'],S.editUnits[i].pick,113+i,false,unitNames[i]+'单位标签')+
   '<div id="wrap-custom-'+i+'"'+(S.editUnits[i].pick==='自定义标签'?'':' hidden')+'>'+inp('custom-'+i,S.editUnits[i].custom,116+i,'不超过 16 个字符',unitNames[i]+'自定义标签')+'</div></div>',
   'unit-row'
  )).join('')
 );
 const msg='<p role="status" id="settings-message" class="notice '+(S.note.settingsTone||'')+'"'+
  (S.note.settings?'':' hidden')+'>'+e(S.note.settings||'')+'</p>';
 return '<div class="settings">'+
  title('设置')+
  general+
  detector+
  msg+
  act(btn('save-settings','保存设置',130,false,'primary')+btn('reset-settings','恢复默认',131,settingsMatch(defaults)))+
  card('关于',quiet('宽温灭火上位机 · 版本 '+APPVER))+
 '</div>'
}
