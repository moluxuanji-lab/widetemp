#!/usr/bin/env python3
"""Compare maintenance rows and settings geometry against the exact Qt reference."""
import sys
sys.dont_write_bytecode=True
import argparse,functools,http.server,json,os,pathlib,shutil,threading
from playwright.sync_api import sync_playwright,expect
from browser import Quiet,ROOT

def run(screens=None):
    srv=http.server.ThreadingHTTPServer(('127.0.0.1',0),functools.partial(Quiet,directory=ROOT))
    threading.Thread(target=srv.serve_forever,daemon=True).start()
    origin='http://127.0.0.1:'+str(srv.server_port)
    checks=0;data={}
    def check(v,desc):
        nonlocal checks
        assert v,desc
        checks+=1
    if screens:screens.mkdir(exist_ok=True,parents=True)
    with sync_playwright() as pw:
        b=pw.chromium.launch(executable_path=os.environ.get('CHROMIUM_EXECUTABLE') or shutil.which('chromium'),args=['--no-sandbox'])
        p=b.new_page(viewport={'width':1200,'height':748},locale='zh-CN')
        errs=[];urls=[]
        p.on('pageerror',lambda e:errs.append(str(e)));p.on('request',lambda r:urls.append(r.url))
        L=lambda id:p.locator('#'+id);C=lambda id:L(id).click()
        def measure(mode,id,fields):
            xs=L(id).bounding_box()
            data[mode+'/'+id]=xs
            check(max(abs(xs[k]-v) for k,v in fields.items())<1.1,(mode,id,xs,fields))
        for mode,suffix in [('浅色','light'),('深色','dark')]:
            p.set_viewport_size({'width':1200,'height':748})
            p.goto(origin+'/index.html');C('nav-settings');L('theme').select_option(mode)
            measure(mode,'theme',{'x':1029,'width':120,'y':315})
            measure(mode,'target',{'x':339,'width':810,'y':112})
            measure(mode,'unit-0',{'x':277,'width':872,'y':591})
            if screens:p.screenshot(path=str(screens/('settings-'+suffix+'.png')))
            C('nav-maintenance')
            for k,y in [('modbus',62),('transfer',118)]:
                measure(mode,'enter-'+k,{'x':228,'y':y,'width':680,'height':48})
            if screens:p.screenshot(path=str(screens/('maintenance-'+suffix+'.png')))
            for width,height in [(1008,700),(1007,700),(840,580),(420,560)]:
                p.set_viewport_size({'width':width,'height':height})
                C('nav-maintenance')
                m=L('content');check(m.evaluate('e=>e.scrollWidth-e.clientWidth<=2'),('maintenance',width))
                r=L('enter-transfer').bounding_box()
                check(0<r['width']<=680 and r['x']+r['width']<=width,('menu',width,r))
                C('enter-transfer');C('maint-back');expect(L('enter-transfer')).to_be_focused()
                C('nav-settings')
                check(m.evaluate('e=>e.scrollWidth-e.clientWidth<=2'),('settings',width))
                L('save-net').scroll_into_view_if_needed()
                check(m.evaluate('e=>e.scrollTop>0'),('vertical scroll',width))
                r=L('net-canTxAddress').bounding_box()
                check(r['x']+r['width']<=width,('setting field',width,r))
        check(not errs,errs);check(all(u.startswith(origin+'/') for u in urls),'no external URLs')
        b.close()
    srv.shutdown()
    if screens:(screens/'geometry.json').write_text(json.dumps(data,indent=2,ensure_ascii=False))
    print(f'PASS: {checks} menu/settings geometry and scroll checks plus browser interaction.')
if __name__=='__main__':
    a=argparse.ArgumentParser();a.add_argument('--screenshots',type=pathlib.Path);run(a.parse_args().screenshots)
