#!/usr/bin/env python3
"""Browser checks for decoded, local-only exceptions and layout."""
import sys
sys.dont_write_bytecode=True
import argparse,functools,http.server,json,os,pathlib,shutil,threading
from playwright.sync_api import sync_playwright,expect
from browser import Quiet,ROOT

def run(screens=None):
 srv=http.server.ThreadingHTTPServer(('127.0.0.1',0),functools.partial(Quiet,directory=ROOT))
 threading.Thread(target=srv.serve_forever,daemon=True).start()
 start_url='http://127.0.0.1:'+str(srv.server_port)+'/';proof={};errors=[];urls=[];checks=0
 def check(v,m):
  nonlocal checks
  assert v,m
  checks+=1
 if screens:screens.mkdir(parents=True,exist_ok=True)
 with sync_playwright() as pw:
  b=pw.chromium.launch(executable_path=os.environ.get('CHROMIUM_EXECUTABLE') or shutil.which('chromium'),args=['--no-sandbox'])
  p=b.new_page(viewport={'width':1200,'height':748},locale='zh-CN')
  p.on('pageerror',lambda e:errors.append(str(e)));p.on('request',lambda r:urls.append(r.url))
  p.set_default_timeout(4000)
  L=lambda k:p.locator('#'+k);C=lambda k:L(k).click();N=lambda k:C('nav-'+k)
  def start(f):p.goto(start_url+'index.html?fixture='+f)
  def go(k):
   N('maintenance')
   if L('maint-back').count():C('maint-back')
   C('enter-'+k)
  def txt(v,t=5000):expect(L('content')).to_contain_text(v,timeout=t)
  def shot(k):
   if screens:p.screenshot(path=str(screens/(k+'.png')))
  def card(i):return L('detectorCard'+str(i))
  start('detector-states');N('settings');L('count').fill('8');L('count').press('Tab')
  for i,u in enumerate(['摄氏度','毫克/立方米','百万分之一']):L('unit-'+str(i)).select_option(u)
  C('save-settings');go('modbus');C('mb-connect');txt('在线，数据有效');txt('1.0.0')
  expect(L('det-state')).to_contain_text('快照时间（')
  for i,v in {2:'已屏蔽',3:'无此槽',4:'在线',5:'未知'}.items():
   expect(card(i).locator('.badge')).to_have_text(v)
   check(card(i).locator('.datum strong').all_text_contents()==['—']*3,('missing values',i))
  expect(card(4).locator('.badge')).to_have_attribute('title','在线，暂无有效帧')
  expect(card(7)).to_contain_text('烟雾故障');check(card(7).locator('.datum strong').all_text_contents()==['-40.0','—','2047.0'],'unaffected')
  expect(card(6).locator('.badge')).to_have_text('离线',timeout=5500)
  check(card(6).locator('.datum strong').all_text_contents().count('—')==0,'offline keeps values')
  for text in ['温度故障','烟雾故障','一氧化碳故障']:expect(card(6)).to_contain_text(text)
  for mode in ['浅色','深色']:
   N('settings');L('theme').select_option(mode);go('modbus')
   for w,h in [(1560,800),(1200,748),(1008,780),(1007,780),(840,580),(720,480),(560,420),(420,560)]:
    p.set_viewport_size({'width':w,'height':h});p.wait_for_timeout(80);card(1).scroll_into_view_if_needed()
    ds=card(1).locator('.datum').evaluate_all("""a=>a.map(e=>{const s=e.querySelector('small'),n=e.querySelector('strong');return {v:n.textContent,u:s.textContent,overflow:e.scrollWidth-e.clientWidth,uo:s.scrollWidth-s.clientWidth,d:s.getBoundingClientRect().top-n.getBoundingClientRect().bottom}})""")
    proof[mode+'/'+str(w)]=ds
    check([z['v'] for z in ds]==['-40.0','516.0','2047.0'],'extremes')
    check(all(z['overflow']<=1 and z['uo']<=1 and z['d']<0 for z in ds),(mode,w,ds))
    box=card(1).bounding_box()
    rows=box['width']<386
    check(box['height']==(184 if rows else 140),(mode,w,box))
    check(card(1).evaluate("e=>getComputedStyle(e).borderTopLeftRadius==='8px'"),'detector radius')
    positions=card(1).locator('.reading>div').evaluate_all('a=>a.map(e=>e.getBoundingClientRect().top)')
    check((len(set(positions))==3 if rows else len(set(positions))==1),(mode,w,positions))
    if w==420:check(rows,'narrow card uses rows')
    if w==1560:check(card(3).bounding_box()['y']==box['y'],'three cards in wide grid')
    shot(('dark' if mode=='深色' else 'light')+'-range-'+str(w))
  p.set_viewport_size({'width':1000,'height':700});N('history')
  p.evaluate("() => { window.origWrite=Storage.prototype.setItem; Storage.prototype.setItem=()=>{throw Error('full')} }")
  try:
   L('metric').focus()
   expect(L('history-recording-status')).to_contain_text('本机记录未保存')
   expect(L('metric')).to_be_focused()
   C('ht-local');expect(L('history-recording-status')).to_be_visible()
  finally:
   p.evaluate("() => { Storage.prototype.setItem=window.origWrite }")
  L('h-field').focus()
  expect(L('history-recording-status')).to_be_hidden()
  expect(L('h-field')).to_be_focused()
  p.set_viewport_size({'width':640,'height':480});go('modbus');C('mb-disconnect');C('mb-connect')
  check(L('content').evaluate('e=>e.scrollTop')==0,'connect keeps scroll at top')
  p.set_viewport_size({'width':1200,'height':748});start('reconnect');go('modbus');C('mb-connect')
  txt('在线，数据有效');txt('连接已中断，数据失效，1 秒后重连');expect(L('mb-restart')).to_be_disabled()
  txt('连接超时，数据失效，2 秒后重连');txt('连接超时，数据失效，4 秒后重连');shot('retry');txt('在线，数据有效',7000)
  C('mb-restart');C('dlg-ok');txt('设备已接受重启请求，请重新连接确认')
  C('mb-connect');txt('连接已中断，数据失效，1 秒后重连');C('mb-disconnect')
  p.wait_for_timeout(1600);expect(L('mb-connect')).to_be_enabled();expect(L('mb-restart')).to_be_disabled()
  start('legacy');go('modbus');C('mb-connect');txt('旧版固件不支持');txt('当前固件未提供探测器数据');expect(L('mb-restart')).to_be_disabled()
  for f,v in [('legacy','此固件不支持整组配置。'),('config-invalid','设备原有配置缺失或无效。请先核对设备配置，禁止写入。'),('config-busy','设备忙，请读取后再操作。'),('config-write-rejected','设备拒绝写入或未能确认持久化，请重新读取。')]:
   start(f);go('modbus');C('mb-connect');txt('在线，数据有效');C('cfg-read')
   if f in ('config-busy','config-write-rejected'):expect(L('cfg-write')).to_be_enabled();C('cfg-write')
   txt(v);expect(L('cfg-write')).to_be_disabled()
  start('timeout');go('modbus');C('mb-connect');txt('连接超时，请检查网线和设备后手动重试')
  start('index-empty');go('transfer');C('pick-logs');txt('index.txt 解析后没有任何合法日志文件名');expect(L('dlg')).not_to_be_visible()
  start('transfer-error');go('transfer')
  with p.expect_file_chooser() as f:C('pick-rbl')
  f.value.set_files(str(ROOT/'fixtures/demo.rbl'));C('upload');txt('传输失败：请检查网络、服务器、文件路径或权限')
  check(not errors,errors);check(all(x.startswith(start_url) for x in urls),'no external URL')
  if screens:(screens/'readings.json').write_text(json.dumps(proof,indent=2,ensure_ascii=False))
  b.close()
 srv.shutdown();print(f'PASS: {checks} focused assertions plus browser expectations.')
if __name__=='__main__':
 a=argparse.ArgumentParser();a.add_argument('--screenshots',type=pathlib.Path);run(a.parse_args().screenshots)
