#!/usr/bin/env python3
"""Run against the actual local entry, never send device traffic."""
import os,argparse,functools,http.server,shutil,threading,tempfile,json,pathlib,re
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
        def goto(k):
            if k in ('modbus','transfer'):
                N('maintenance')
                if L('maint-back').count():C('maint-back')
                C('enter-'+k)
            else:N(k)
        for k in ['controller','rx','tx','fire','maintenance','ether','history','device','settings']:
            N(k);check(L('nav-'+k).get_attribute('aria-current')=='page',k)
            check(L('content').locator('h1').count()==1,k+' page')
        for width in (1008,1007,840,720,560,420,1200):
            p.set_viewport_size({'width':width,'height':748})
            p.wait_for_timeout(30);check(p.locator('aside').bounding_box()['width']==(58 if width<1008 else 204),width)
        C('fold');check(p.locator('aside').bounding_box()['width']==58,'collapse');C('fold')
        N('controller');C('ctrl-start');txt('在线');C('ctrl-stop')
        N('rx');C('rx-start');txt('已接收CAN数据');C('rx-stop')
        N('tx');L('cab').select_option('4');L('temp').fill('83');L('temp').press('Tab');C('tx-start');p.wait_for_timeout(1200);expect(L('tx-detail')).to_contain_text('发送');C('tx-stop')
        N('fire')
        for i in range(16): L('fire-'+str(i)).check();check(L('fire-'+str(i)).is_checked(),i)
        C('fire-once');txt('报文已发送');C('fire-start');C('fire-stop');txt('持续发送已停止')
        N('settings');L('theme').select_option('深色');shot('settings-dark');L('count').fill('4');L('count').press('Tab')
        for i,u in enumerate(('摄氏度','%','%')):L('unit-'+str(i)).select_option(u)
        C('save-units');txt('数值不变')
        L('unit-0').select_option('自定义标签');L('custom-0').fill('°F');C('save-units');txt('需要数值换算')
        L('custom-0').fill('测温');C('save-units')
        N('controller');check(L('controller-table').locator('tbody tr').count()==4,'persisted count')
        N('settings');L('net-udpPort').fill('17224');C('save-net');txt('不能相同');L('net-udpPort').fill('7800');C('save-net');txt('重新打开上位机后生效')
        L('target').fill('999.3.2.1');C('save-target');txt('IPv4 单播')
        L('target').fill('192.168.123.111');C('save-target');txt('进行中的操作不切换')
        goto('modbus');expect(L('mb-restart')).to_be_disabled();C('mb-connect');txt('在线，数据有效');shot('modbus-dark')
        L('slot').select_option('2');L('metric').select_option('3');C('mb-restart');C('dlg-cancel');expect(L('mb-restart')).to_be_enabled()
        N('settings');L('target').fill('192.168.123.112');C('save-target');N('maintenance');expect(L('mb-restart')).to_be_disabled()
        C('mb-disconnect');C('mb-connect');txt('在线，数据有效');C('mb-restart');C('dlg-ok');txt('设备已接受重启请求，请重新连接确认')
        goto('transfer');files('pick-rbl',['demo.rbl']);C('upload');expect(L('progress')).not_to_have_attribute('value','0');C('stop-transfer');expect(L('progress')).to_have_attribute('value','0')
        C('pick-logs');p.locator('[name=pick-log]').nth(0).check();p.locator('[name=pick-log]').nth(1).check();C('dlg-ok');txt('2 个文件')
        C('pick-logs');C('dlg-cancel');txt('0 个文件')
        C('pick-logs');p.locator('[name=pick-log]').nth(0).check();C('dlg-ok')
        with p.expect_download() as d:C('download-logs')
        check(d.value.suggested_filename=='data.log','download fixture')
        L('transferLog').fill('手动标注');N('controller');N('maintenance');expect(L('transferLog')).to_have_value('手动标注')
        N('ether');check(L('eth-log').bounding_box()['height']==192,'Qt-sized eth log');expect(L('eth-auto')).to_be_disabled()
        L('port').fill('32000');L('port').press('ArrowUp');p.locator('.native-arrows button').nth(1).click();expect(L('port')).to_have_value('32000')
        C('eth-connect');expect(L('eth-log')).to_have_value(re.compile('自动：开始发送配置序列',re.S));C('clear-eth');expect(L('eth-log')).to_have_value('')
        N('device');expect(L('cfg-write')).to_be_disabled();files('cfg-load',['demo.wdcfg.json']);txt('未写入设备');expect(L('cfg-smokeThreshold')).to_have_value('322')
        C('cfg-save');L('filename').fill('copy.wdcfg.json')
        with p.expect_download() as d:C('dlg-ok')
        check(json.loads(pathlib.Path(d.value.path()).read_text())['smokeThreshold']==322,'round-trip draft')
        C('cfg-read');expect(L('cfg-write')).to_be_enabled();L('cfg-temperatureWarning').fill('150');C('cfg-write');expect(L('dlgbody')).to_contain_text('二级温度阈值必须高于一级');C('dlg-ok')
        L('cfg-temperatureWarning').fill('75');C('cfg-write');txt('已保存并读回确认');C('cfg-default');C('dlg-cancel');expect(L('cfg-temperatureWarning')).to_have_value('75');C('cfg-default');C('dlg-ok');expect(L('cfg-temperatureWarning')).to_have_value('80')
        N('history');check(L('history-table').locator('tbody tr').count()>0,'history')
        C('ht-mcu');expect(L('export-mcu')).to_be_disabled();files('import-mcu',['data.log','data_0.log']);txt('读入 2 行，跳过无法解析的 1 行。')
        L('h-field').select_option('2');expect(L('h-slot')).to_be_disabled();C('export-mcu')
        with p.expect_download() as d:C('dlg-ok')
        check('detector_8_smoke_raw' in pathlib.Path(d.value.path()).read_text(encoding='utf-8-sig'),'CSV')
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
