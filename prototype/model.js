/* SPDX-License-Identifier: GPL-3.0-or-later. Offline simulation; no equipment I/O. */
'use strict';
const PRESETS=[['℃','摄氏度'],['mg/m³','mg/m^3','毫克/立方米','%'],['ppm','百万分之一','%']];
const CAN_RATES=[1000,800,500,250,125,100,50,20,10];
const NETWORK={canTimeoutSec:3};
const DEFS={schema:'widetemp-device-configuration',version:1,businessEthernetPosition:'A',smokeThreshold:300,temperatureWarning:80,temperatureAlarm:120,detectorMask:0,bmsMask:0,cabinet:1,brightness:7};
const RANGES={smokeThreshold:[1,520,'烟雾阈值'],temperatureWarning:[1,200,'一级温度阈值'],temperatureAlarm:[1,200,'二级温度阈值'],detectorMask:[0,255,'探测器屏蔽位图'],bmsMask:[0,1,'BMS 屏蔽'],brightness:[0,100,'亮度']};
const clone=o=>JSON.parse(JSON.stringify(o));
const key=k=>'widetemp.prototype.1.'+k;
function stored(k,v){try{return JSON.parse(localStorage.getItem(key(k)))??clone(v)}catch{return clone(v)}}
function save(k,v){try{localStorage.setItem(key(k),JSON.stringify(v));return true}catch{return false}}
function ip(v){const a=String(v).trim().split('.');return a.length===4&&a.every(n=>/^(0|[1-9][0-9]{0,2})$/.test(n)&&+n<=255)}
function validNetwork(n){
 if(!Number.isInteger(+n.canTimeoutSec)||+n.canTimeoutSec<1||+n.canTimeoutSec>86400)return '超时必须在 1 至 86400 秒之间。';
 return '';
}
function customError(i,s){
 if(!s.trim()||s.length>16)return '自定义标签须为 1 至 16 个字符。';
 if(/[\p{Cc}\p{Cf}\p{Cs}\p{Zl}\p{Zp}<>&]/u.test(s)||[...s].some(c=>c.length>1))return '自定义标签不能包含换行、控制字符或 <、>、&。';
 const val=s.trim().normalize('NFKC').replace(/\s/g,'').toLowerCase();
 const blocked=[['°f','f','degf','fahrenheit','华氏','华氏度','k','kelvin','开尔文','%'],
 ['μg/m3','μg/m^3','ug/m3','ug/m^3','g/m3','g/m^3','kg/m3','kg/m^3','微克/立方米','克/立方米','ppb','ppm'],
 ['ppb','ppt','mg/m3','mg/m^3','μg/m3','μg/m^3','ug/m3','ug/m^3','毫克/立方米','微克/立方米']];
 return blocked[i].includes(val)?'此单位需要数值换算；本设置仅改标签，请用原生单位或其他标签。':'';
}
function validCfg(o){
 if(!o||typeof o!=='object'||Array.isArray(o)||Object.keys(o).length!==10||o.schema!==DEFS.schema||o.version!==1)
  return '不支持此整组配置文件格式或版本。';
 if(!['A','B'].includes(o.businessEthernetPosition))return '配置的业务以太网位置必须为 A 或 B。';
 for(const [k,[lo,hi,label]] of Object.entries(RANGES)){
  if(!Number.isInteger(o[k])||o[k]<0||o[k]>65535)return '整组配置含缺失或无效的整数参数。';
  if(o[k]<lo||o[k]>hi)return label+'超出允许范围。';
 }
 if(!Number.isInteger(o.cabinet)||o.cabinet<1||o.cabinet>3)return '电池柜编号超出允许范围。';
 return o.temperatureWarning>=o.temperatureAlarm?'二级温度阈值必须高于一级。':'';
}
function parseMcu(text,file){
 const rows=[];let skip=0;const ls=text.split('\n');if(ls.pop())skip++;
 for(const [i,line] of ls.entries()){
  const l=line.replace(/\r$/,'').replace(/^\0/,'');
  if(new TextEncoder().encode(l).length>255||l.includes('\0')){skip++;continue}
  const c=l.split(','),v=c.slice(1).map(Number),iso=c[0].replace(' ','T')+'Z',dt=new Date(iso);
  if(c.length!==18||!/^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d$/.test(c[0])||!Number.isFinite(+dt)||dt.toISOString().slice(0,19)!==iso.slice(0,-1)||
   !c.slice(1).every((k,j)=>/^-?\d+$/.test(k)&&v[j]>=(j%2===0?-32768:0)&&v[j]<=(j%2===0?32767:65535))){skip++;continue}
  rows.push([file,i+1,c[0],...v]);
 }
 return {rows,skip};
}
function csv(rows){
 return '\ufeff'+rows.map(r=>r.map(v=>{let s=String(v??'');if((/^[=+@-]/.test(s.trim())&&!/^-?\d+(\.\d+)?([eE][+-]?\d+)?$/.test(s.trim()))||/^[\t\r\n]/.test(s))s="'"+s;
 return '"'+s.replace(/"/g,'""')+'"'}).join(',')).join('\r\n')+'\r\n';
}
const stamp=()=>new Date().toLocaleString('sv-SE');
const FIXLOG=(k=0)=>new Date(Date.UTC(2026,1,4,13,1,2+k)).toISOString().slice(0,19).replace('T',' ')+',-4,0,12,2,13,3,14,4,15,5,16,6,17,7,-32768,65535,-50\r\n';
const defaults={theme:'跟随系统',count:8,target:'192.168.123.100',units:PRESETS.map(x=>({pick:x[0],custom:''})),net:NETWORK,can:{index:0,can0:{rate:250,listenOnly:false},can1:{rate:250,listenOnly:false}}};
const rawPref=stored('preferences',defaults);
const normalizeNet=n=>({canTimeoutSec:Math.max(1,Math.min(86400,Number(n?.canTimeoutSec)||NETWORK.canTimeoutSec))});
const normalizeCan=c=>({
 index:Math.max(0,Math.min(7,Number(c?.index)||0)),
 can0:{rate:CAN_RATES.includes(Number(c?.can0?.rate))?Number(c.can0.rate):250,listenOnly:Boolean(c?.can0?.listenOnly)},
 can1:{rate:CAN_RATES.includes(Number(c?.can1?.rate))?Number(c.can1.rate):250,listenOnly:Boolean(c?.can1?.listenOnly)}
});
const pref={...defaults,...rawPref,count:Math.max(1,Math.min(8,Number(rawPref?.count)||8)),net:normalizeNet(rawPref?.net),can:normalizeCan(rawPref?.can)};
const unit=i=>pref.units[i].pick==='自定义标签'?pref.units[i].custom.trim():pref.units[i].pick;
const canReady=()=>S.canOpen&&S.canRunning!==0;
const canCfg=ch=>S.canConfigs[ch]||{rate:250,listenOnly:false};
const canWritable=()=>canReady()&&!canCfg(S.canSelected).listenOnly;
const canSource=()=>canReady()?('设备 '+S.canIndex+' · CAN'+S.canSelected):'——';
const canStatusText=()=>canReady()?(canSource()+' · '+canCfg(S.canSelected).rate+' kbit/s · '+(canCfg(S.canSelected).listenOnly?'只听':'正常')):'请先在 CAN 网关打开通道';
const S={
 page:'maintenance',maint:'maintenance',canSub:'menu',ht:'live',compact:innerWidth<1008,editTheme:pref.theme,editCount:pref.count,net:{...pref.net},editUnits:clone(pref.units),target:pref.target,note:{},
 canOpen:false,canIndex:pref.can.index,canRunning:0,canSelected:0,canConfigs:{0:{...pref.can.can0},1:{...pref.can.can1}},canError:'',
 rx:false,rxReady:false,rxStatus:'■ 尚未开始监听',rxTone:'quiet',
 temp:25,cab:1,tx:false,txSim:false,txHigh:false,txStatus:'■ 未开始发送',txDetail:'',
 mb:'off',mbStatus:'未连接',mbTarget:'',detState:'未连接',sessionSample:false,ticks:0,slot:1,metric:0,samples:[],
 files:[],logTarget:'',payload:null,progType:1,progress:0,progressStarted:false,busy:false,transferToken:0,transferLog:'',result:'',uploadError:'',downloads:[],
 history:stored('history',[]),mcu:[],mcuHint:'导入 MCU 日志（data.log / data_0…94.log）查看各探测器曲线与原值。',filters:{local:[1,0],mcu:[1,0]},sel:{local:-1,mcu:-1},
 cfg:{...DEFS},cfgShown:false,cfgRead:'',cfgBusy:false,cfgStatus:'尚未读取设备',draftStatus:'仅保存在本机，不写入设备。',devices:{},names:new Set()
};
