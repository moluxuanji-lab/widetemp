const APPVER='0.1.0',netNames=['CAN 接收来源 IP','CAN 监听端口','CAN 发送目标 IP','CAN 发送目标端口','CAN 发送本机网卡','CAN 离线超时（秒）'],unitNames=['温度','烟雾','CO'];
function settings(){
 let target=card('维护连接',
  field('控制器维护口 IP','target',inp('target',S.target,128))+
  quiet(S.note.target||'Modbus、设备配置和文件传输共用，不改控制器或网卡。')+
  btn('save-target','保存目标 IP',130)
 );
 let units=card('探测器读数单位',
  quiet('仅改标签，不换算数值；% 仅用于原值已是百分比的烟雾或 CO。')+
  PRESETS.map((common,i)=>field(unitNames[i],'unit-'+i,
   '<div class="unit-control">'+sel('unit-'+i,[...common,'自定义标签'],S.editUnits[i].pick,113+i,false,unitNames[i]+'单位标签')+
   '<div id="wrap-custom-'+i+'"'+(S.editUnits[i].pick==='自定义标签'?'':' hidden')+'>'+inp('custom-'+i,S.editUnits[i].custom,116+i,'不超过 16 个字符',unitNames[i]+'自定义标签')+'</div></div>',
   'unit-row'
  )).join('')+
  (S.note.units?quiet(S.note.units):'')+
  btn('save-units','保存单位标签',119)
 );
 let net=card('本机通信',
  Object.entries(S.net).map(([k,v],i)=>field(netNames[i],'net-'+k,
   k==='canTxBindAddress'
    ?sel('net-'+k,[['','自动（系统默认路由）'],...(v?[[v,v+'（当前未检测到）']]:[])],v,124,false,netNames[i])
    :typeof NETWORK[k]==='number'
     ?spin('net-'+k,v,1,k.endsWith('Sec')?86400:65535,[126,121,127,122,124,123][i],netNames[i])
     :inp('net-'+k,v,[126,121,127,122,124,123][i],'',netNames[i])
  )).join('')+
  quiet(S.note.net||'重启上位机后生效。')+
  btn('save-net','保存本机通信',129)
 );
 return '<div class="settings">'+
  title('设置')+
  card('外观',field('主题','theme',sel('theme',['浅色','深色','跟随系统'],pref.theme,111)))+
  target+
  card('探测器显示',field('本机显示数量','count',spin('count',pref.count,1,8,112,'本机显示数量','减少探测器显示数量','增加探测器显示数量'))+quiet('Modbus 显示 '+Math.min(pref.count,8)+' 个，上限 8 个。'))+
  units+
  net+
  card('关于',quiet('宽温灭火上位机 · 版本 '+APPVER))+
 '</div>'
}
function device(){const c=S.cfg,v=!!S.cfgRead&&S.cfgRead===pref.target;let fields=Object.entries(RANGES).map(([k,[a,b,l]],i)=>field(l,'cfg-'+k,spin('cfg-'+k,c[k],a,b,97+i,l))).join('');return title('设备配置')+'<fieldset><legend>设备</legend>'+quiet('配置写入仅支持维护口。读取前请先断开运行时间页。')+field('业务以太网位置','cfg-position',sel('cfg-position',[['','未选择'],'A','B'],c.businessEthernetPosition,91,S.cfgBusy))+(S.cfgShown?'<div class="cfg-full"'+(S.cfgBusy?' inert':'')+'>'+fields+'</div>':'')+act(btn('cfg-read','读取',92,S.cfgBusy)+btn('cfg-write','写入',93,!v||S.cfgBusy)+btn('cfg-default','恢复默认',94,!v||S.cfgBusy))+quiet(S.cfgStatus)+'</fieldset><fieldset><legend>配置文件</legend>'+act(btn('cfg-load','载入',96,S.cfgBusy)+btn('cfg-save','保存',95,!c.businessEthernetPosition||S.cfgBusy))+quiet(S.draftStatus)+'</fieldset>'}
