# Qt TFTP：libcurl

上位机仅使用 libcurl 实现 TFTP。Linux 构建前安装带 TFTP 的 libcurl 8.14 及以上开发包和 Qt Widgets/Network/Sql；测试另需 Qt Test。可用 `-DCURL_DIR=<CURLConfig.cmake 所在目录>` 指定依赖。Windows CI 使用同一 MinGW 工具链构建固定版本 libcurl 8.23.0，校验源码 SHA-256，验证后静态链接并随包附上许可证。

Qt 定时推进 libcurl multi，取消时移除传输并关闭句柄。下载临时文件由 QSaveFile 管理，提交成功前不报告下载完成；取消及失败不会覆盖原文件。取消上传不能撤回设备已接收的内容。

无初始响应或数据/确认一直没有新进展时，上位机约 12 秒报错；没有整文件总时限。单个 TFTP 包的重发由 libcurl 管理，不保证固定重发节奏。对端可能在本地提交前已收到最后的 ACK；本地保存失败仍显示失败。

- [libcurl multi interface](https://curl.se/libcurl/c/libcurl-multi.html)
- [multi example](https://curl.se/libcurl/c/multi-app.html)
- [CURLOPT_CONNECTTIMEOUT_MS](https://curl.se/libcurl/c/CURLOPT_CONNECTTIMEOUT_MS.html)
- [CURLOPT_TFTP_NO_OPTIONS](https://curl.se/libcurl/c/CURLOPT_TFTP_NO_OPTIONS.html)

TFTP 页面不显示服务器地址或端口。正式和台架固件统一使用板上原生维护网口 `e0`（`192.168.123.100/24`，无网关），TFTP 仍使用 UDP 69。上一版本的 TFTP 使用另一地址，切换时应同时更新上位机和应用固件。业务网口 `e1`（W5500）不变；回环测试直接注入本机 UDP 对端。

## Windows 本地构建（PowerShell，Qt 6.12 MinGW）

从仓库根目录运行，先确保同一套 Qt MinGW 的 `gcc.exe`、`g++.exe`、CMake 和 Ninja 在 PATH：

```powershell
$curlDir = & .github/scripts/build-windows-tftp-curl.ps1 -WorkDirectory "$PWD/build/curl" -CCompiler (Get-Command gcc.exe).Source
cmake -S 20260201_czxmhxt -B build/desktop -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_COMPILER=$((Get-Command g++.exe).Source)" "-DCURL_DIR=$curlDir"
cmake --build build/desktop --parallel
```

Qt Creator 使用同一个 MinGW Kit，在项目的 CMake 配置添加 `CURL_DIR`，值为上一步输出的目录。
