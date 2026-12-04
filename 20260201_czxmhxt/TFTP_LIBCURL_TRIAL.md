# libcurl TFTP 对照试验（非发布配置）

CMake 普通本地构建默认保留 Qt UDP，不引入新依赖。Windows CI 发布构建明确选择 libcurl 8.23.0 静态链接，并运行同一组回归测试。对照构建需提供具有
TFTP 支持的 libcurl 开发包（CMake 可发现 CURL，最低 8.14），在新的构建
目录配置 `-DWIDETEMP_TFTP_LIBCURL=ON`。应用和 `tests/tftp-download`
各自使用此开关；OFF/ON 应使用独立构建目录。不自动切换或重发整个上传任务。

两版复用现有 TFTP 界面、停止按钮、文件上限与 QSaveFile 原子下载。取消
只停止本地传输，不撤回设备已接收的上传内容。libcurl 版不启用 TFTP 协商
选项，保持 512 字节数据块；客户端只用配置的 IPv4 和端口直连，不使用代理。
Qt 用单调时钟检查最长约 12 秒没有新数据或确认，不设文件传输总时长上限。
libcurl 自身的重发节奏不等同于当前 Qt 的 2 秒一包、最多 5 次重发。

| 比较项 | 默认 Qt UDP | libcurl 试验 |
| --- | --- | --- |
| 保存失败确认 | 保存成功前不发送最后一个 ACK | libcurl 即使先发最终 ACK，本地仍只在 QSaveFile 成功后报告完成 |
| 短块/空块结尾 | 成功后的重复尾块会重新 ACK | 完成后连接关闭，不做重复尾块 ACK |
| 传中无回应 | 默认约 2 秒会主动重发 ACK | 测试的 libcurl 8.14.1 版本没有在 3.5 秒内发 ACK 重试；对端重发 DATA 时可继续 |

Windows 采用 libcurl 时，仍应保留 Qt UDP 作为独立构建选项。不要把设备看到的最终 ACK
当成本地文件保存成功。需要 Windows 编译、部署和实板独立验收；这里没有
改变固件、网络设置或设备。
