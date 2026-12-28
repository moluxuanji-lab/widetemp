# Qt TFTP：libcurl

上位机仅使用 libcurl 实现 TFTP。Linux 构建前安装带 TFTP 的 libcurl 8.14 及以上开发包和 Qt Widgets/Network；测试另需 Qt Test。可用 `-DCURL_DIR=<CURLConfig.cmake 所在目录>` 指定依赖。Windows CI 使用同一 MinGW 工具链构建固定版本 libcurl 8.23.0，校验源码 SHA-256，验证后静态链接并随包附上许可证。

Qt 定时推进 libcurl multi，取消时移除传输并关闭句柄。下载临时文件由 QSaveFile 管理，提交成功前不报告下载完成；取消及失败不会覆盖原文件。取消上传不能撤回设备已接收的内容。

Windows 连接非回环地址时，确认上传后先读取同一目标的日志索引，内容直接丢弃。首次授权或 UDP 回包受阻时，读请求可以重试，设备不会提前占用固件写入槽。设备明确回复索引不存在、拒绝访问或不支持时也可继续上传。没有回包则终止，不自动重新上传整包。日志索引读取不能保证后续所有 UDP 包都会到达。

板端仅在尚未收到第一块数据、来源 IP 和端口一致且写请求逐字节相同时，从原传输端口重发 ACK 0，沿用原先的重试预算。不同文件、不同来源或传输中的新写请求仍受单写入限制。

无初始响应或数据/确认一直没有新进展时，上位机约 12 秒报错；没有整文件总时限。单个 TFTP 包的重发由 libcurl 管理，不保证固定重发节奏。对端可能在本地提交前已收到最后的 ACK；本地保存失败仍显示失败。

- [libcurl multi interface](https://curl.se/libcurl/c/libcurl-multi.html)
- [multi example](https://curl.se/libcurl/c/multi-app.html)
- [CURLOPT_CONNECTTIMEOUT_MS](https://curl.se/libcurl/c/CURLOPT_CONNECTTIMEOUT_MS.html)
- [CURLOPT_TFTP_NO_OPTIONS](https://curl.se/libcurl/c/CURLOPT_TFTP_NO_OPTIONS.html)

从「设备维护 → 文件传输」上传程序或下载日志。TFTP 使用 UDP 端口 69，与 Modbus 和设备配置共用「设置 → 常规与通信」中的「控制器维护口 IP」。点击「保存设置」后，新传输使用新目标，已开始的事务仍使用原目标。

交付时请将程序放在当前用户可写的目录。以下路径均相对于 `Widetemp.exe` 所在目录，启动时的工作目录不影响保存位置。

- `logs/widetemp-desktop.log` 记录上位机的文件传输操作；超过 1 MiB 时按 `.1`–`.3` 轮转，保留 3 个备份。
- `downloaded_logs/` 保存默认设备的索引和下载文件，其他设备按 IPv4 地址分子目录保存。

程序不会自动迁移旧工作目录中的日志。手动导出的文件仍保存在用户选择的位置。

## Windows 本地构建（PowerShell，Qt 6.12 MinGW）

从仓库根目录运行，先确保同一套 Qt MinGW 的 `gcc.exe`、`g++.exe`、CMake 和 Ninja 在 PATH：

```powershell
$curlDir = & .github/scripts/build-windows-tftp-curl.ps1 -WorkDirectory "$PWD/build/curl" -CCompiler (Get-Command gcc.exe).Source
cmake -S widetemp-desktop -B build/desktop -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_COMPILER=$((Get-Command g++.exe).Source)" "-DCURL_DIR=$curlDir"
cmake --build build/desktop --parallel
```

Qt Creator 使用同一个 MinGW Kit，在项目的 CMake 配置添加 `CURL_DIR`，值为上一步输出的目录。
