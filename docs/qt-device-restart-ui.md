# Qt 设备重启入口

「Modbus 运行时间」页的维护操作区显示一个带电源图标的「重启」按钮。
图标与文字属于同一个按钮。没有可用的安全重启通道时按钮禁用，本草稿没有接入真实重启。

若后续接入可用后端，按钮第一次点击只打开确认框，默认和 Esc 均为取消。
明确点击确认框内的「重启」才派发一次请求；等待期间不能重复提交。
取消、关闭窗口、确认前能力失效都不派发。旧请求的完成通知不能解锁新请求。
按钮完成只表示后端结束处理，不代表设备一定已完成重启。

本改动没有加入协议功能码、网络写入、MCU 复位或持久化逻辑。
真实重启须在另一条经批准的改动中明确身份、授权、适用范围、重复请求处理和失联后的结果确认；
默认发布包不应启用未经批准的重启通道。仅在隔离台架验证也不能替代生产授权与防护。
与启动交接相关的结果证据须同启用该能力的固件版本匹配，不把 TCP 断线当作重启成功。

## 只在本机验证界面

~~~sh
cmake -S 20260201_czxmhxt -B build/restart -DWIDETEMP_BUILD_RESTART_TESTS=ON
cmake --build build/restart --target widetemp_restart_button_test
ctest --test-dir build/restart --output-on-failure -R widetemp_restart_button
~~~

多配置生成器在构建时加 --config Release，CTest 时加 -C Release。
测试使用假后端记录本地界面派发，不打开网络连接或操作板卡。
