#!/usr/bin/env python3
"""Check maintenance/CAN menu cards and settings alignment/scroll behavior."""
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
        for mode,suffix in [('浅色','light'),('深色','dark')]:
            p.set_viewport_size({'width':1200,'height':748})
            p.goto(origin+'/index.html');C('nav-settings');L('theme').select_option(mode)
            expect(L('content').locator('h1')).to_have_text('设置')
            theme_box=L('theme').bounding_box();lbl_box=p.locator('label[for=theme]').bounding_box()
            data[mode+'/theme']=theme_box
            check(theme_box['width']<=261,(mode,'theme width',theme_box))
            check(abs((theme_box['y']+theme_box['height']/2)-(lbl_box['y']+lbl_box['height']/2))<=1.5,(mode,'theme vertical center'))
            check(L('target').bounding_box()['width']<=261,(mode,'target width'))
            check(L('unit-0').bounding_box()['width']<=261,(mode,'unit width'))
            if screens:p.screenshot(path=str(screens/('settings-'+suffix+'.png')))
            C('nav-maintenance')
            expect(L('enter-modbus')).to_contain_text('设备连接')
            expect(L('enter-modbus')).to_contain_text('运行状态、版本信息、设备配置')
            for k in ('modbus','transfer'):
                xs=L('enter-'+k).bounding_box()
                data[mode+'/enter-'+k]=xs
                check(xs['width']<=761 and xs['height']>=68,(mode,k,xs))
            if screens:p.screenshot(path=str(screens/('maintenance-'+suffix+'.png')))
            C('nav-can')
            for k in ('gateway','rx','tx'):
                xs=L('enter-'+k).bounding_box()
                check(xs['width']<=761 and xs['height']>=68,(mode,'can-'+k,xs))
            for width,height in [(1008,700),(1007,700),(840,580),(420,560)]:
                p.set_viewport_size({'width':width,'height':height})
                C('nav-maintenance')
                m=L('content');check(m.evaluate('e=>e.scrollWidth-e.clientWidth<=2'),('maintenance',width))
                r=L('enter-transfer').bounding_box()
                check(0<r['width']<=761 and r['x']+r['width']<=width,('menu',width,r))
                C('enter-transfer');C('maint-back');expect(L('enter-transfer')).to_be_focused()
                C('nav-settings')
                check(m.evaluate('e=>e.scrollWidth-e.clientWidth<=2'),('settings',width))
                L('save-settings').scroll_into_view_if_needed()
                expect(L('save-settings')).to_be_in_viewport(ratio=1)
                # A compact form may fit at the normal height. Force overflow to
                # exercise scrolling at every width, independently of font metrics.
                p.set_viewport_size({'width':width,'height':360})
                m.evaluate('e=>e.scrollTop=0')
                L('save-settings').scroll_into_view_if_needed()
                check(m.evaluate('e=>e.scrollTop>0'),('vertical scroll',width))
                expect(L('save-settings')).to_be_in_viewport(ratio=1)
                p.set_viewport_size({'width':width,'height':height})
                r=L('net-canTimeoutSec').bounding_box()
                check(r['x']+r['width']<=width,('setting field',width,r))
        check(not errs,errs);check(all(u.startswith(origin+'/') for u in urls),'no external URLs')
        b.close()
    srv.shutdown()
    if screens:(screens/'geometry.json').write_text(json.dumps(data,indent=2,ensure_ascii=False))
    print(f'PASS: {checks} menu/settings geometry and scroll checks plus browser interaction.')
if __name__=='__main__':
    a=argparse.ArgumentParser();a.add_argument('--screenshots',type=pathlib.Path);run(a.parse_args().screenshots)
