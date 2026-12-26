#!/usr/bin/env python3
"""Check monospace Qt log boxes, upload progress, and gateway configuration."""
import sys
sys.dont_write_bytecode=True
import argparse,functools,http.server,json,os,pathlib,shutil,threading
from playwright.sync_api import sync_playwright,expect
from browser import Quiet,ROOT

def run(screens=None):
 srv=http.server.ThreadingHTTPServer(('127.0.0.1',0),functools.partial(Quiet,directory=ROOT))
 threading.Thread(target=srv.serve_forever,daemon=True).start()
 count=0;bounds={}
 def check(v,m):
  nonlocal count
  assert v,m
  count+=1
 with sync_playwright() as w:
  b=w.chromium.launch(executable_path=os.environ.get('CHROMIUM_EXECUTABLE') or shutil.which('chromium'),args=['--no-sandbox'])
  p=b.new_page(viewport={'width':1200,'height':748},locale='zh-CN');err=[]
  p.on('pageerror',lambda e:err.append(str(e)))
  L=lambda k:p.locator('#'+k);C=lambda k:L(k).click()
  for mode in ['浅色','深色']:
   p.goto('http://127.0.0.1:'+str(srv.server_port)+'/index.html')
   C('nav-settings');L('theme').select_option(mode);C('nav-ether')
   for k in ['eth-log','clear-eth','etherIp','bmsIp','eth-connect']:
    bounds[mode+'/'+k]=[L(k).bounding_box()[a] for a in ('x','y','width','height')]
   check(L('eth-log').bounding_box()['height']==192,'eth-log height')
   check(L('eth-log').evaluate('e=>getComputedStyle(e).fontWeight')=='400','eth-log normal weight')
   check(L('etherIp').bounding_box()['width']<=261,'etherIp max width')
   expect(L('eth-log')).to_have_attribute('readonly','');L('port').fill('32000');L('port').press('ArrowUp')
   expect(L('port')).to_have_value('32001');p.locator('.native-arrows button').last.click();expect(L('port')).to_have_value('32000')
   C('nav-maintenance');C('enter-transfer')
   for k in ['transferLog','progress','clear-transfer','stop-transfer']:
    bounds[mode+'/'+k]=[L(k).bounding_box()[a] for a in ('x','y','width','height')]
   check(L('transferLog').bounding_box()['height']==192,'transferLog height')
   check(L('transferLog').evaluate('e=>getComputedStyle(e).fontWeight')=='400','transferLog normal weight')
   check(L('progress').bounding_box()['height']==22,'progress height')
   expect(L('pick-rbl')).to_have_text('选择固件')
   expect(L('upload')).to_have_text('开始上传')
   meter=p.locator('.qt-progress > span');expect(meter).to_have_text('')
   with p.expect_file_chooser() as f:C('pick-rbl')
   f.value.set_files(str(ROOT/'fixtures/demo.rbl'));C('upload');expect(meter).to_have_text('20%')
   check(meter.bounding_box()==L('progress').bounding_box(),'progress stays on top of bar')
   C('stop-transfer');expect(meter).to_have_text('0%');expect(L('progress')).to_have_attribute('value','0')
   if screens:
    screens.mkdir(parents=True,exist_ok=True)
    p.screenshot(path=str(screens/('transfer-'+('dark' if mode=='深色' else 'light')+'.png')))
   for w,h in [(840,580),(420,560)]:
    p.set_viewport_size({'width':w,'height':h})
    check(L('content').evaluate('e=>e.scrollWidth-e.clientWidth<=2'),'no horizontal scroll')
    check(L('transferLog').bounding_box()['height']==192,'keep log height')
   p.set_viewport_size({'width':1200,'height':748})
  check(not err,err);b.close()
 if screens:(screens/'geometry.json').write_text(json.dumps(bounds,indent=2,ensure_ascii=False))
 srv.shutdown();print(f'PASS: {count} log and progress geometry assertions plus Playwright interactions.');print(bounds)
if __name__=='__main__':
 a=argparse.ArgumentParser();a.add_argument('--screenshots',type=pathlib.Path);run(a.parse_args().screenshots)
