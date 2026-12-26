const APPVER='0.1.0',unitNames=['温度','烟雾','CO'];
function settings(){
 let target=card('维护连接',
  field('控制器维护口 IP','target',inp('target',S.target,128))+
  (S.note.target?quiet(S.note.target):'')+
  btn('save-target','保存目标 IP',130)
 );
 let units=card('探测器读数单位',
  PRESETS.map((common,i)=>field(unitNames[i],'unit-'+i,
   '<div class="unit-control">'+sel('unit-'+i,[...common,'自定义标签'],S.editUnits[i].pick,113+i,false,unitNames[i]+'单位标签')+
   '<div id="wrap-custom-'+i+'"'+(S.editUnits[i].pick==='自定义标签'?'':' hidden')+'>'+inp('custom-'+i,S.editUnits[i].custom,116+i,'不超过 16 个字符',unitNames[i]+'自定义标签')+'</div></div>',
   'unit-row'
  )).join('')+
  (S.note.units?quiet(S.note.units):'')+
  btn('save-units','保存单位标签',119)
 );
 let canCard=card('CAN 通信',
  field('CAN 离线超时（秒）','net-canTimeoutSec',spin('net-canTimeoutSec',S.net.canTimeoutSec,1,86400,123,'CAN 离线超时（秒）'))+
  (S.note.net?quiet(S.note.net):'')+
  btn('save-net','保存本机通信',129)
 );
 return '<div class="settings">'+
  title('设置')+
  card('外观',field('主题','theme',sel('theme',['浅色','深色','跟随系统'],pref.theme,111)))+
  target+
  card('探测器显示',field('本机显示数量','count',spin('count',pref.count,1,8,112,'本机显示数量','减少探测器显示数量','增加探测器显示数量')))+
  units+
  canCard+
  card('关于',quiet('宽温灭火上位机 · 版本 '+APPVER))+
 '</div>'
}
