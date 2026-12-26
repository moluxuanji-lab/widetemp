/* SPDX-License-Identifier: GPL-3.0-or-later. Offline simulation; no equipment I/O. */
'use strict';
const PRESETS=[['℃','°C','摄氏度'],['mg/m³','mg/m^3','毫克/立方米','%'],['ppm','百万分之一','%']];
const NETWORK={canRxAddress:'192.168.60.100',canRxPort:17224,canTxAddress:'192.168.60.100',canTxPort:4001,canTxBindAddress:'',canTimeoutSec:3};
const DEFS={schema:'widetemp-device-configuration',version:1,businessEthernetPosition:'A',smokeThreshold:300,temperatureWarning:80,temperatureAlarm:120,detectorMask:0,bmsMask:0,cabinet:1,brightness:7};
const RANGES={smokeThreshold:[1,520,'烟雾阈值'],temperatureWarning:[1,200,'一级温度阈值'],temperatureAlarm:[1,200,'二级温度阈值'],detectorMask:[0,255,'探测器屏蔽位图'],bmsMask:[0,1,'BMS 屏蔽'],cabinet:[1,3,'电池柜编号'],brightness:[0,100,'亮度']};
const clone=o=>JSON.parse(JSON.stringify(o));
const key=k=>'widetemp.prototype.1.'+k;
function stored(k,v){try{return JSON.parse(localStorage.getItem(key(k)))??clone(v)}catch{return clone(v)}}
function save(k,v){try{localStorage.setItem(key(k),JSON.stringify(v));return true}catch{return false}}
function ip(v){const a=String(v).trim().split('.');return a.length===4&&a.every(n=>/^(0|[1-9][0-9]{0,2})$/.test(n)&&+n<=255)}
function validNetwork(n){
 if(!['canRxPort','canTxPort'].every(k=>Number.isInteger(+n[k])&&+n[k]>=1&&+n[k]<=65535))return '端口必须在 1 至 65535 之间。';
 if(!Number.isInteger(+n.canTimeoutSec)||+n.canTimeoutSec<1||+n.canTimeoutSec>86400)return '超时必须在 1 至 86400 秒之间。';
 if(!ip(n.canRxAddress)||!ip(n.canTxAddress))return 'CAN 地址必须是有效的 IPv4 地址。';
 if(n.canTxBindAddress&&!ip(n.canTxBindAddress))return '发送网卡必须是有效的 IPv4 地址或自动。';
 return '';
}
function customError(i,s){
 if(!s.trim()||s.trim().length>16)return '自定义标签须为 1 至 16 个字符。';
 if(/[\p{Cc}\p{Cf}\p{Cs}\p{Zl}\p{Zp}<>&]/u.test(s)||[...s].some(c=>c.length>1))return '自定义标签不能包含换行、控制字符或 <、>、&。';
 const val=s.trim().normalize('NFKC').replace(/\s/g,'').toLowerCase();
 const blocked=[['°f','f','degf','fahrenheit','华氏','华氏度','k','kelvin','开尔文','%'],
 ['μg/m3','μg/m^3','ug/m3','ug/m^3','g/m3','g/m^3','微克/立方米','克/立方米'],['ppb','μmol/mol','十亿分之一','mg/m3','mg/m^3']];
 return blocked[i].includes(val)?'该单位需要数值换算，不能只改变标签。':'';
}
function validCfg(o){
 if(!o||typeof o!=='object'||Array.isArray(o)||Object.keys(o).length!==10||o.schema!==DEFS.schema||o.version!==1)
  return '不支持此整组配置文件格式或版本。';
 if(!['A','B'].includes(o.businessEthernetPosition))return '配置的业务以太网位置必须为 A 或 B。';
 for(const [k,[lo,hi,label]] of Object.entries(RANGES)){
  if(!Number.isInteger(o[k])||o[k]<0||o[k]>65535)return '整组配置含缺失或无效的整数参数。';
  if(o[k]<lo||o[k]>hi)return label+'超出允许范围。';
 }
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
const defaults={theme:'跟随系统',count:8,target:'192.168.123.100',units:PRESETS.map(x=>({pick:x[0],custom:''})),net:NETWORK};
const rawPref=stored('preferences',defaults);
const normalizeNet=n=>Object.fromEntries(Object.keys(NETWORK).map(k=>[k,n&&n[k]!==undefined?n[k]:NETWORK[k]]));
const pref={...defaults,...rawPref,count:Math.max(1,Math.min(8,Number(rawPref?.count)||8)),net:normalizeNet(rawPref?.net)};
const unit=i=>pref.units[i].pick==='自定义标签'?pref.units[i].custom.trim():pref.units[i].pick;
const S={
 page:'maintenance',maint:'maintenance',ht:'local',compact:innerWidth<1008,net:{...pref.net},editUnits:clone(pref.units),target:pref.target,note:{},
 rx:false,rxReady:false,rxStatus:'■ 尚未开始监听',rxTone:'quiet',
 temp:25,cab:1,tx:false,txSim:false,txHigh:false,txIface:'',txStatus:'■ 已停止发送',txDetail:'',
 mb:'off',mbStatus:'未连接',mbTarget:'',detState:'未连接',sessionSample:false,ticks:0,slot:1,metric:0,samples:[],
 files:[],logTarget:'',payload:null,progType:0,progress:0,progressStarted:false,busy:false,transferToken:0,transferLog:'',result:'',uploadError:'',downloads:[],
 etherIp:'192.168.60.100',port:22080,bmsIp:'192.168.60.11',eth:false,ethSeen:false,ethLog:'',
 history:stored('history',[]),mcu:[],mcuHint:'先用文件传输功能按需下载 data.log 或 data_0.log–data_94.log，再选择本地文件。这里只读取原值，不主动访问设备；MCU 日志未记录 CO 或状态。',filters:{local:[1,0],mcu:[1,0]},sel:{local:-1,mcu:-1},
 cfg:{...DEFS,businessEthernetPosition:''},cfgShown:false,cfgRead:'',cfgStatus:'尚未读取设备',draftStatus:'载入文件不会写入设备。',devices:{},names:new Set()
};
