#!/usr/bin/env python3
"""Run against the actual local entry, never send device traffic."""
import os,argparse,functools,http.server,shutil,threading,json,pathlib,re
from playwright.sync_api import sync_playwright, expect
ROOT=pathlib.Path(__file__).resolve().parents[1]

class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self,*_):pass

def run(url,screens=None):
    records=0
    def check(v,m):
        nonlocal records
        assert v,m
        records+=1
    with sync_playwright() as w:
        b=w.chromium.launch(executable_path=os.environ.get('CHROMIUM_EXECUTABLE') or shutil.which('chromium'),args=['--no-sandbox'])
        p=b.new_page(viewport={'width':1200,'height':748},locale='zh-CN',accept_downloads=True)
        p.set_default_timeout(4000)
        err=[];requests=[]
        p.on('pageerror',lambda q:err.append(str(q)))
        p.on('request',lambda r:requests.append(r.url))
        p.goto(url)
        L=lambda i:p.locator('#'+i);C=lambda i:L(i).click();N=lambda i:C('nav-'+i)
        def txt(v):expect(L('content')).to_contain_text(v)
        def files(i,names):
            with p.expect_file_chooser() as chooser:C(i)
            chooser.value.set_files([str(ROOT/'fixtures'/name) for name in names])
        def shot(name):
            if screens:
                screens.mkdir(parents=True,exist_ok=True)
                p.screenshot(path=str(screens/(name+'.png')))
        def goto_maint(k):
            N('maintenance')
            if L('maint-back').count():C('maint-back')
            C('enter-'+k)
        def goto_can(k):
            N('can')
            if L('can-back').count():C('can-back')
            C('enter-'+k)
        for k in ['maintenance','can','settings']:
            N(k);check(L('nav-'+k).get_attribute('aria-current')=='page',k)
            check(L('content').locator('h1').count()==1,k+' page')
        check(L('nav-settings').get_attribute('aria-label')=='设置','settings aria-label')
        for width in (1008,1007,840,720,560,420,1200):
            p.set_viewport_size({'width':width,'height':748})
            p.wait_for_timeout(30);check(p.locator('aside').bounding_box()['width']==(58 if width<1008 else 204),width)
        C('fold');check(p.locator('aside').bounding_box()['width']==58,'collapse');C('fold')

        # CAN Rx/Tx without open channel
        goto_can('rx')
        check(L('rx-stop').count()==0,'single CAN monitor toggle button')
        expect(L('rx-start')).to_have_text('开始监听')
        expect(L('rx-status')).to_have_text('■ 尚未开始监听')
        C('rx-start')
        expect(L('rx-status')).to_have_text('▲ 请先在 CAN 网关打开通道')
        goto_can('tx')
        expect(L('tx-start')).to_be_disabled()

        # CAN Gateway open -> start CAN0 normal -> Rx -> Tx -> switch listen-only -> close
        goto_can('gateway')
        C('can-device')
        C('can-start-0');C('dlg-ok')
        expect(L('can-route-0')).to_be_checked()
        goto_can('rx')
        # Replay the old listener callback after restarting, without a timing race.
        p.evaluate("""() => {
            const original=window.setTimeout, callbacks=[];
            window.setTimeout=(fn,ms,...args)=>ms===320?callbacks.push(fn):original(fn,ms,...args);
            try {
                for(let i=0;i<3;i++)document.querySelector('#rx-start').click();
                callbacks[0]();
            } finally {window.setTimeout=original}
        }""")
        expect(L('rx-status')).to_contain_text('等待 CAN 数据')
        C('rx-start')
        idle_box=L('rx-start').bounding_box()
        C('rx-start')
        expect(L('rx-start')).to_have_text('停止监听')
        active_box=L('rx-start').bounding_box()
        check(all(abs(idle_box[k]-active_box[k])<=1 for k in ('x','y','width','height')),'fixed toggle geometry')
        expect(L('rx-status')).to_have_text('● 已接收 CAN 数据')
        C('rx-start')
        expect(L('rx-start')).to_have_text('开始监听')
        expect(L('rx-status')).to_have_text('■ 已停止监听')
        goto_can('tx')
        expect(L('tx-temp')).to_have_value('25')
        C('tx-level-1');expect(L('tx-temp')).to_have_value('80')
        L('tx-temp').fill('201');expect(L('tx-start')).to_be_disabled()
        L('tx-temp').fill('');expect(L('tx-start')).to_be_disabled()
        L('tx-temp').fill('42');expect(L('tx-level-1')).to_have_attribute('aria-pressed','false')
        C('tx-start');expect(L('dlg')).to_contain_text('42 ℃');C('dlg-ok')
        expect(L('tx-temp')).to_be_disabled();C('tx-stop');expect(L('tx-temp')).to_be_enabled()
        C('tx-level-1');C('tx-start');C('dlg-cancel');expect(L('tx-stop')).to_be_disabled()
        C('tx-level-2');expect(L('tx-level-2')).to_have_attribute('aria-pressed','true')
        C('tx-start');C('dlg-ok');p.wait_for_timeout(1200);expect(L('tx-detail')).to_contain_text('发送');C('tx-stop')
        goto_can('gateway')
        C('can-start-1');L('dlg-can-mode').select_option('1');C('dlg-ok')
        L('can-route-1').click()
        goto_can('tx')
        expect(L('tx-start')).to_be_disabled()
        expect(L('tx-level-0')).to_have_attribute('aria-pressed','true')
        expect(L('tx-temp')).to_have_value('25')
        goto_can('gateway')
        C('can-device')

        # Settings
        N('settings')
        expect(L('content').locator('h1')).to_have_text('设置')
        reset=L('reset-settings')
        expect(reset).to_be_disabled()
        msg=L('settings-message')
        L('unit-0').select_option('自定义标签');L('custom-0').fill('备用')
        L('unit-0').select_option('℃')
        expect(reset).to_be_disabled();expect(msg).to_be_hidden()
        L('theme').select_option('深色')
        expect(msg).to_contain_text('仅供预览')
        N('can')
        check(p.evaluate("document.documentElement.classList.contains('dark')"),'preview across pages')
        p.reload();N('settings');expect(L('theme')).to_have_value('跟随系统')
        for i,blocked in [(1,['kg/m³','kg/m^3','ppm','PPB']),(2,['ppt','μg/m3','ug/m^3','毫克/立方米','微克/立方米'])]:
            L('unit-'+str(i)).select_option('自定义标签')
            for label in blocked:
                L('custom-'+str(i)).fill(label);C('save-settings')
                expect(msg).to_contain_text('此单位需要数值换算')
            C('reset-settings')
        check(p.evaluate("['μmol/mol','十亿分之一'].every(s=>customError(2,s)==='')"),'Qt CO custom labels')
        for field,value in [('target','192.0.2.2'),('net-canTimeoutSec','9')]:
            L(field).fill(value);expect(reset).to_be_enabled()
            reset.press('Space');expect(reset).to_be_disabled()
            expect(L('save-settings')).to_be_focused();expect(msg).to_be_hidden()
        L('unit-0').select_option('摄氏度');expect(reset).to_be_enabled()
        C('reset-settings');C('save-settings');txt('已保存，所有设置已生效')
        L('target').fill('192.0.2.3');expect(msg).to_contain_text('有未保存的更改')
        C('reset-settings')
        L('theme').select_option('深色');shot('settings-dark');expect(L('count')).to_have_count(0)
        for i,u in enumerate(('摄氏度','%','%')):L('unit-'+str(i)).select_option(u)
        L('net-canTimeoutSec').fill('5')
        L('target').fill('999.3.2.1');C('save-settings');txt('IPv4 单播')
        L('unit-0').select_option('自定义标签');L('custom-0').fill('°F')
        L('target').fill('192.168.123.111');C('save-settings');txt('需要数值换算')
        L('custom-0').fill('测温')
        before=p.evaluate("localStorage.getItem(key('preferences'))")
        p.evaluate('''() => {
            window.originalSet = Storage.prototype.setItem;
            Storage.prototype.setItem = () => { throw new Error('storage unavailable') };
        }''')
        try:
            C('save-settings');expect(msg).to_contain_text('无法保存设置')
            expect(msg).to_contain_text('当前主题仅供预览')
            expect(L('theme')).to_have_value('深色')
            check(p.evaluate("localStorage.getItem(key('preferences'))")==before,'failed write preserved storage')
            check(p.evaluate('pref.target===defaults.target && pref.net.canTimeoutSec===3'),'failed write preserved runtime')
        finally:
            p.evaluate('() => { Storage.prototype.setItem = window.originalSet }')
        C('save-settings');txt('已保存，所有设置已生效')
        L('custom-0').fill('测温2');expect(msg).to_contain_text('有未保存的更改')
        L('custom-0').fill('测温');expect(msg).to_be_hidden()
        reset.press('Enter');expect(msg).to_contain_text('已恢复为默认设置')
        expect(L('save-settings')).to_be_focused()
        p.reload();N('settings');expect(L('theme')).to_have_value('深色')
        check('重启上位机' not in L('content').inner_text(),'no restart hint text')

        # Device connection + embedded Device Config
        N('maintenance');expect(L('enter-modbus')).to_contain_text('设备连接');expect(L('enter-modbus')).to_contain_text('运行状态、版本信息、设备配置')
        goto_maint('modbus');expect(L('mb-restart')).to_be_disabled();expect(L('mb-factory')).to_be_disabled();expect(L('cfg-read')).to_be_disabled()
        expect(L('cfg-load')).to_have_text('导入配置')
        expect(L('cfg-save')).to_have_text('导出配置')
        expect(L('cfg-draft-status')).to_be_hidden()
        check(L('cfg-status').bounding_box()['y']<L('cfg-read').bounding_box()['y'],'config status above buttons')
        board=p.locator('.board-row .kv span')
        check(board.first.bounding_box()['y']==board.last.bounding_box()['y'],'board summaries share row')
        expect(p.locator('.mb-summary-grid .kv').last.locator('b')).to_have_text(['–','–'])
        files('cfg-load',['demo.wdcfg.json']);txt('未写入设备');expect(L('cfg-smokeThreshold')).to_have_value('322')
        C('cfg-save');L('filename').fill('copy')
        with p.expect_download() as d:C('dlg-ok')
        check(d.value.suggested_filename=="copy.wdcfg.json","configuration export extension")
        draft=json.loads(pathlib.Path(d.value.path()).read_text())
        check(draft['smokeThreshold']==322 and draft['version']==2 and len(draft)==8,'round-trip draft')
        check('businessEthernetPosition' not in draft and 'cabinet' not in draft,'retired IDs')
        C('mb-connect');expect(L('mb-state')).to_have_text('在线');txt('1.0.0');expect(L('det-state')).to_contain_text('快照时间（');shot('modbus-dark')
        C('cfg-read');C('mb-disconnect');C('mb-connect');expect(L('mb-state')).to_have_text('在线')
        expect(L('cfg-write')).to_be_disabled()
        C('cfg-read');expect(L('cfg-write')).to_be_enabled()
        expect(p.locator('.det-slot')).to_have_count(8)
        L('cfg-detectorCount').fill('2');C('cfg-write');C('dlg-ok')
        expect(p.locator('.det-slot')).to_have_count(2)
        L('cfg-detectorCount').fill('8');C('cfg-write')
        expect(p.locator('.det-slot')).to_have_count(8)
        L('cfg-temperatureWarning').fill('150');C('cfg-write');expect(L('dlgbody')).to_contain_text('二级温度阈值必须高于一级');C('dlg-ok')
        L('cfg-temperatureWarning').fill('75');C('cfg-write');txt('已保存并读回确认')
        L('cfg-temperatureWarning').fill('72')
        goto_can('tx');expect(L('tx-level-1')).to_contain_text('75 ℃')
        N('maintenance');L('cfg-temperatureWarning').fill('75')
        C('cfg-default');C('dlg-cancel');expect(L('cfg-temperatureWarning')).to_have_value('75')
        C('cfg-default');C('dlg-ok');expect(L('cfg-temperatureWarning')).to_have_value('80')
        goto_can('tx');expect(L('tx-level-1')).to_contain_text('80 ℃');N('maintenance')
        C('mb-restart');C('dlg-cancel');expect(L('mb-restart')).to_be_enabled()
        N('settings');L('target').fill('192.168.123.112');C('save-settings');N('maintenance');expect(L('mb-restart')).to_be_disabled()
        expect(L('cfg-read')).to_be_disabled();expect(L('cfg-write')).to_be_disabled()
        C('mb-disconnect');C('mb-connect');expect(L('mb-state')).to_have_text('在线');C('mb-restart');C('dlg-ok');txt('重启已受理，请重连')

        # File transfer
        goto_maint('transfer')
        expect(L('pick-logs')).to_have_text('选择日志列表')
        expect(L('content').get_by_role('heading',name='固件上传')).to_be_visible()
        expect(L('pick-rbl')).to_have_text('选择固件')
        expect(L('upload')).to_have_text('开始上传')
        check('primary' not in (L('upload').get_attribute('class') or ''),'neutral upload button')
        check(L('progType').locator('option').all_text_contents()==['应用程序','出厂备份'],'shortened combo labels')
        C('upload');expect(L('upload-error')).to_be_visible()
        files('pick-rbl',['demo.rbl']);expect(L('upload-error')).to_be_hidden()
        C('upload');expect(L('progress')).not_to_have_attribute('value','0');C('stop-transfer');expect(L('progress')).to_have_attribute('value','0')
        C('pick-logs');p.locator('[name=pick-log]').nth(0).check();p.locator('[name=pick-log]').nth(1).check();C('dlg-ok');txt('2 个文件')
        C('pick-logs');C('dlg-cancel');txt('0 个文件')
        C('pick-logs');p.locator('[name=pick-log]').nth(0).check();C('dlg-ok')
        with p.expect_download() as d:C('download-logs')
        check(d.value.suggested_filename=='data.log','download fixture')
        L('transferLog').fill('手动标注');N('can');N('maintenance');expect(L('transferLog')).to_have_value('手动标注')

        check(L('nav-history').count()==0,'history navigation removed')
        p.reload();N('settings');expect(L('target')).to_have_value('192.168.123.112');expect(L('custom-0')).to_have_value('测温')
        check(not err,err);check(all(x.startswith(url.rsplit('/',1)[0]+'/') or x.startswith('blob:') for x in requests),requests)
        b.close()
    print(f'PASS: {records} explicit checks plus Playwright interactions.')
if __name__=='__main__':
    a=argparse.ArgumentParser();a.add_argument('--screenshots',type=pathlib.Path);a.add_argument('--url');args=a.parse_args()
    if args.url: run(args.url,args.screenshots)
    else:
        s=http.server.ThreadingHTTPServer(('127.0.0.1',0),functools.partial(Quiet,directory=ROOT))
        threading.Thread(target=s.serve_forever,daemon=True).start()
        try:run('http://127.0.0.1:'+str(s.server_port)+'/index.html',args.screenshots)
        finally:s.shutdown()
