# 宽温灭火上位机 · 网页原型

外观与操作以当前 PR #93 的 Qt Widgets `widetemp-desktop/`（含 `526c9158` 周立功 USB CAN 网关与整合后的设备连接/配置界面）为参考，不以 Figma 为参考。
本目录运行 `python3 -m http.server 8765 --bind 127.0.0.1`，浏览器打开 `http://127.0.0.1:8765/index.html`。也可直接打开文件；各浏览器对 `file:` 的本地存储策略不同。

网页所有 CAN、Modbus、重启、恢复出厂固件、上传与配置动作均为离线模拟，只处理浏览器内的状态和用户主动选择的本机文件。不会发送设备命令，不实现硬件接口。浏览器下载、窗口外壳、系统文件框与原生 Qt 不等同。设置与本机历史存在这个浏览器，不写固件或操作系统。

- 顶级导航包括「设备维护」「数据曲线」「CAN 通信」和「设置」。在「设备维护」中，「设备连接」与「设备配置」共用会话，「文件传输」单独进入。「CAN 通信」包含网关、接收和发送。
- 「数据曲线」默认展示「实时曲线」。「本机历史」使用浏览器存储，「MCU 日志」可导入本机文件。存储失败时，三个页签上方都会出现提示。
- 在「设置」中可以预览主题。点击「恢复默认」只改草稿，点击「保存设置」才会保存整组更改。保存失败时保留草稿和预览，便于重试。
- `fixtures/demo.wdcfg.json`：10 键 V1 草稿，可载入、另存与重新读入；载入不是写入，隐藏的 `businessEthernetPosition` / `cabinet` 字段在读写与草稿往返中保留。
- `fixtures/data.log` 和 `data_0.log`：八路探测器原始样本，第二份含 1 条坏行。
- `fixtures/demo.rbl`：普通文本，只用来测试选择与模拟上传，不能烧录。
- URL 加 `?fixture=detector-states`，设备维护 → 设备连接 → 连接可演示读数极值、屏蔽、无此槽、在线无有效帧、未知、间歇故障及离线保留。
- `?fixture=reconnect`：已连后模拟中断、1/2/4 秒重试、恢复，也可在等待中主动断开。
- 其他合成状态：`timeout`、`legacy`、`config-invalid`、`config-busy`、`config-write-rejected`、`index-empty`、`transfer-error`。加同样的 URL 参数后执行相应的连接、读取、写入、选日志或上传动作即可。
- 原接口不上报单探测器火警级别，网页卡片显示“火警未知”。故障时保留其他有效通道；离线保留已有读数和故障。
- 测试需要 Python Playwright 与 Chromium，可用 `CHROMIUM_EXECUTABLE` 指定浏览器路径。网页自身无第三方运行时依赖。

## 回归
- `python3 tests/browser.py`：实际点击、USB CAN 网关开关/通道/收发联动、共享会话设备配置、文件载入/另存、CSV 导出与设置持久化。
- `python3 tests/scenarios.py` 覆盖模拟连接、断线、历史存储失败与恢复，以及两种主题下八种窗口宽度的长单位、读数极值和卡片布局。
- `python3 tests/log_layout.py`：传输日志区、上传进度与深浅色窗口缩放。
- `python3 tests/menu_settings_layout.py`：设备维护/CAN 菜单和设置宽度、深浅色以及缩窄窗口后的滚动和返回焦点。
