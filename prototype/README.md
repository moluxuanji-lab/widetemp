# 宽温灭火上位机 · 网页原型

外观与操作以 Qt Widgets 的 `widetemp-desktop/` 在 `30353c7cd54b777ebe8fe8fe249fca829195764e` 为参考，不以 Figma 为参考。
本目录运行 `python3 -m http.server 8765 --bind 127.0.0.1`，浏览器打开 `http://127.0.0.1:8765/index.html`。也可直接打开文件；各浏览器对 `file:` 的本地存储策略不同。

网页所有控制器、CAN、Modbus、重启、上传与配置动作均为离线模拟，只处理浏览器内的状态和用户主动选择的本机文件。不会发送设备命令，不实现硬件接口。浏览器下载、窗口外壳、系统文件框与原生 Qt 不等同。设置与本机历史存在这个浏览器，不写固件或操作系统。

- `fixtures/demo.wdcfg.json`：10 键 V1 草稿，可载入、另存与重新读入；载入不是写入。
- `fixtures/data.log` 和 `data_0.log`：八路探测器原始样本，第二份含 1 条坏行。
- `fixtures/demo.rbl`：普通文本，只用来测试选择与模拟上传，不能烧录。
- URL 加 `?fixture=detector-states`，设置显示 8 个后，维护 → Modbus → 连接可演示读数极值、屏蔽、无此槽、在线无有效帧、未知、间歇故障及离线保留。
- `?fixture=reconnect`：已连后模拟中断、1/2/4 秒重试、恢复，也可在等待中主动断开。
- 其他合成状态：`timeout`、`legacy`、`config-invalid`、`config-busy`、`config-write-rejected`、`index-empty`、`transfer-error`。加同样的 URL 参数后执行相应的连接、读取、写入、选日志或上传动作即可。
- 原接口不上报单探测器火警级别，网页卡片显示“火警未知”。故障时保留其他有效通道；离线保留已有读数和故障。
- 测试需要 Python Playwright 与 Chromium，可用 `CHROMIUM_EXECUTABLE` 指定浏览器路径。网页自身无第三方运行时依赖。

## 回归
- `python3 tests/browser.py`：实际点击、编辑、勾选、文件载入/另存、CSV 导出与设置持久化。
- `python3 tests/scenarios.py`：实际连接/断线、离线故障、失败与恢复，以及长单位与三组极值的双主题七种窗口检查。
- `python3 tests/log_layout.py`：两个日志区、上传进度与控制器配置端口，以及深浅色与部分窗口缩放。三个命令均可加 `--screenshots 本地目录`。
- `python3 tests/menu_settings_layout.py`：维护菜单和设置宽度、深浅色以及缩窄窗口后的滚动和返回焦点。
