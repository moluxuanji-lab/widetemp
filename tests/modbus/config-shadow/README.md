# 整组配置离线测试

本目录仅构建主机测试。不加入固件，不启动 Modbus 服务，也不访问控制板或真实 Flash。FC16 起始地址是测试约定，不是已经启用的设备接口。

- 一次验证 A/B 位、烟雾阈值、两级温度阈值、探测器和 BMS 屏蔽、电池柜编号、亮度。探测器屏蔽占两个寄存器，当前 8 路只允许位 0 至 7。
- 由模拟后端验证完整保存、读取回验、拒绝非法参数、恢复内置默认和 CRC 损坏回退。每次写非活动槽，测试模拟两个槽独立的情况。
- 测试逐字节中断写入，但不能证明实板 Flash 的掉电行为。接入前需验证旧配置迁移、物理擦除边界、重启和维护口地址，以及写入超时后通过设备读回确定结果。旧 JSON 路径不由本测试移除。

```sh
cmake -S tests/modbus/config-shadow -B build/config-shadow
cmake --build build/config-shadow
ctest --test-dir build/config-shadow --output-on-failure
```
