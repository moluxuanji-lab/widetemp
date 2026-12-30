# Widetemp

本仓库包含 STM32F407 应用固件、Bootloader 和 Windows Qt 上位机。

项目自有代码采用 GPL-3.0-or-later。第三方代码沿用各自目录或源文件中标注的许可证和版权声明。
源码构建要求 Qt 6；Windows 上位机发布包使用 [Qt 6.12.0](https://download.qt.io/official_releases/qt/6.12/6.12.0/single/)。
上位机 TFTP 依赖启用 TFTP 的 libcurl；本地构建与打包说明见 [Qt TFTP](widetemp-desktop/TFTP.md)。

向 `main` 推送或提交 Pull Request 会触发 GitHub Actions 构建。推送 `v*` 标签会在所有产物生成后创建 GitHub Release。

```sh
git tag -a v0.1.0 -m "v0.1.0"
git push origin v0.1.0
```

| 发布附件 | 用途 |
| --- | --- |
| `widetemp-application-v0.1.0.hex` / `widetemp-application-v0.1.0.bin` | 应用固件。烧写 BIN 时使用地址 `0x08020000`。 |
| `widetemp-bootloader-v0.1.0.hex` / `widetemp-bootloader-v0.1.0.bin` | Bootloader。烧写 BIN 时使用地址 `0x08000000`。 |
| `widetemp-application-v0.1.0.rbl` | QBoot 应用 OTA 升级包，可在上位机中选择上传。 |
| `widetemp-application-v0.1.0.elf` / `widetemp-bootloader-v0.1.0.elf` | 固件调试与符号分析。 |
| `widetemp-windows-x64-v0.1.0.zip` | Windows x64 上位机。完整解压后运行 `Widetemp.exe`。 |
| `widetemp-all-v0.1.0.zip` | 全量发布包，包含上述固件、上位机 ZIP 和包内文件的 `SHA256SUMS.txt`，一次下载即可取得全部发布文件。 |
| `SHA256SUMS.txt` | 发布附件的 SHA-256 校验值（包含全量发布包）。 |

## 设备配置

上位机按维护 IP 和端口保存成功读取的整组配置，重新打开时自动显示。写入后以读回确认的值更新。导入和手动编辑只改变草稿。连接后需先读取当前设备，才能写入或恢复默认值。

按编号勾选需要屏蔽的探测器。超出安装数量的编号不可编辑，保留原有屏蔽位。BMS 单独勾选。

## 终端调试

在「设备维护 → 终端调试」选择一种连接。构建上位机需要 Qt Serial Port 模块（`qtserialport`）。

- **串口终端**连接控制板 UART1，选择对应 COM 口，默认 115200、8N1、无流控。插入转接器后可点「刷新」。行尾默认 CR。
- **Telnet 终端**默认使用设置中已保存的维护 IP 和端口 23，也可单独输入其他主机地址。行尾默认 CRLF。Telnet 明文传输，仅在可信维护网络使用。连接后本项目固件会将控制台从 UART1 切到 Telnet，断开后恢复。

点击「连接」后，可在终端内直接键入，使用方向键和 Tab 操作设备 Shell，也可在底部输入单行命令并回车发送。可用 `version` 查看版本。设备已有回显时保持「本地回显」关闭。
切换页面会保留连接，完成调试请点击「断开连接」。重新连接会清屏，需保留记录时先用「保存输出」导出当前缓冲区（最多 5000 行，UTF-8）。

## USB CAN 通信

Windows x64 上位机使用周立功 USBCAN-2E-U。安装设备驱动和 Microsoft Visual C++ 2013 x64 运行库。
GitHub Release 上位机 ZIP 已包含周立功 x64 SDK，请完整解压后运行。自行编译时，将周立功 x64 SDK 的 `zlgcan.dll` 和完整的 `kerneldlls` 文件夹放在 `Widetemp.exe` 同级目录。
GitHub Actions 从 v0.1.0 上位机发行包提取 SDK，请保留该附件。更新 SDK 时同步修改下载地址和 `tools/package_zlg.py` 中的 SDK 文件集合 SHA-256。打包时检查 x64 DLL 和配置，发布前逐文件比对 SDK 内容。

使用 `tools/release.py` 打包时必须将环境变量 `ZLGCAN_SDK_ROOT` 指向包含这两项的 SDK 目录。确需产生不含 CAN 运行库的包时，显式设置 `WIDETEMP_ALLOW_MISSING_ZLGCAN=1`，工具会输出警告；该归档不能直接使用 USB CAN。

在「CAN 通信 → CAN 网关」选择设备索引并点击「打开设备」。打开成功后显示 CAN0、CAN1。
点击对应的「启动」，选择波特率和工作模式后确认。全部通道可以统一启动或停止。
默认波特率为 250 kbit/s。两个通道同时启动时，单选按钮指定收发通道；切换时会停止原通道的监听和仿真发送。
在「探测器编码」选择 1–8 或输入 1–254，点击「编码」后通过选定的网关通道依次发送三帧，第一帧后等待 50 ms，第二帧后等待 1200 ms。编码前停止仿真发送，并只连接待编码的探测器。发送完成不代表探测器已保存编号。
只听模式禁止发送。停止通道后设备保持打开，关闭设备时自动停止全部通道。
在「CAN 接收」点击「开始监听」。探测器列表跟随维护连接读到的安装数量。没有配置时显示全部通道，配置范围外有报警或故障时会自动展开。仅在隔离台架使用「CAN 发送」，切换页面后发送会继续，停止时请点击「停止发送」或关闭设备。
「CAN 发送」提供常温（25 ℃）、1级火警、2级火警三个预设，也可以手动输入 0–200 ℃ 的整数。发送期间锁定温度，停止后可修改。两级火警默认使用 80 ℃、120 ℃。读取设备配置或写入并读回成功后使用设备阈值，未保存的草稿不影响预设。断开维护连接或切换维护目标后恢复默认阈值。阈值变更会停止正在发送的火警预设。选择预设不会发送，点击「开始发送」并确认后每 500 ms 交替发送温度和本机时间，每种帧的目标周期均为 1 秒。总线忙时跳过本次发送，不补发积压帧。切换通道或断线后回到常温。
