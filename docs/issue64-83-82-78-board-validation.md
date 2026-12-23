# Issue #83/#82/#78/#64 实板验证记录

2026-12-24，STM32F407ZE 控制板，RT-Thread 5.1.0。测试使用 J-Link（SWD 4000 kHz）、
COM5（115200 8N1）、维护口 `192.168.123.100:502`（PC `192.168.123.11/24`）和
USBCAN-2E-U 通道 1；执行器与真实灭火输出已隔离。验证对象为实现提交
`0455ef420904f67c1cbe2c89c4a4bcfe1e337a22`（PR #91）；后续提交仅修正
`tests/mainwindow-settings` 测试源文件列表与本验证记录，不改变固件源码。

**结论**：四个 issue 的关键路径均已在同一提交构建的固件上实板复现/验证：畸形 CAN
帧在发布固件串口可见；pflash 运行统计写入失败后自动重试并保留重启计数；旧设置全 FF
且无正式配置时维护口 FC16 与串口单字段修改均恢复成功；升级后应用自确认、重启满
3 次未确认自动回滚 `factory`、Modbus 与 Qt 恢复出厂入口均触发 Bootloader 恢复。
未修改 RT-Thread/FlashDB/QBoot 等第三方源码。

## 版本与产物

| 项 | 值 / SHA-256 |
| --- | --- |
| 实现提交 | `0455ef420904f67c1cbe2c89c4a4bcfe1e337a22` |
| 应用 `rtthread.bin` | 357360 B，`4c5badc86232e154bee86125cc83019f2692ee08023d04b963d9696477519d3c` |
| Bootloader `rtthread.bin` | 124360 B，`de0202cd0d9e0d3977efb6cb7865645106a23936d1afcf866a223121c59c7766` |
| 当前 head 应用 RBL (`good-0455ef4.rbl`) | 295045 B，`9b8252bb324ab03ad61a40f76f2d462ebc85ff902658ba6aa1e69c2785782e61`，`pkg_crc=0x20BBB5DA`，`raw=357360`，`pkg=294949` |
| 故障注入应用 RBL (`bad-0455ef4.rbl`) | 274552 B，`fb1c62be7638345ae774e7b058ab5fe5f44bd1349d9ad88aa0f0e55018b2d751`，`pkg_crc=0x8789E6E0`；当前 head 临时在 `main()` 执行 `udf #0` 后循环 |
| 配置破坏诊断 RBL (`diag78b-0455ef4.rbl`) | 295232 B，`5b16471a9313cacce94851470a32854a1fdee70e8250519074492be8b9b9b63d`；当前 head 临时导出 `corrupt78`：删除 `cfg_v1_0/1` 并以 12 B 全 FF 写 `kv_blob_setting`，持久化操作与 0455ef4 一样降到存储线程优先级 |
| 运行统计写入失败诊断 RBL (`diag82-0455ef4.rbl`) | 295273 B，`7ef55cdcb600184054cca951f7323d4b85d82dbc21155c0995fea2d264fcae9f`，`pkg_crc=0x8541BB2E`；当前 head 临时让首次 `kv_blob_running` 写入返回 `FDB_WRITE_ERR` 并走原错误日志路径 |
| 刷前 512 KiB 片内 Flash 备份 | `backup_internal_512k.bin`，`0164bedbe85e0d895514306da65afa94579ed5d61f2224e8193f2f9fcea08e0e`（本地保留） |
| 烧录校验 | `tools/probe.py download bootloader`（`0x08000000`）与 `application`（`0x08020000`）均 `Verify successful.` |

诊断 RBL 均为当前实现提交的临时未提交补丁，仅用于实板故障注入，不进入仓库；补丁
保存在 `build/board-issues/patch_bad.patch`、`patch_diag78.patch`、`patch_diag82.patch`。
所有证据日志保存在本地 `build/board-issues/`。

## #64 升级自确认、自动回滚与恢复出厂

1. **OTA 自确认**（`f1_ota_confirm.log`）：经 TFTP 上传 `good-0455ef4.rbl` 到
   `/download/`，应用自动重启后 Bootloader 记录：

   ```
   [I/bootstate] pending firmware detected; trial 1/3 (crc=0x20BBB5DA)
   [I/Qboot] Release firmware success from download to app.
   12-24 03:11:33 I/bootstate: application confirmed (generation 35)
   ```

2. **Modbus 恢复出厂入口**（`f2_factory_modbus.log`）：写 FC06 `0x0311=1` 收到原样应答；
   应用记录 `factory firmware restore requested (generation 36)` 并复位；Bootloader
   记录 `factory restore requested`、`factory image queued: raw=357360 pkg=294949
   crc=0x20BBB5DA`、释放后应用在 `generation 38` 确认。

3. **Qt 上位机恢复出厂入口**（`f9_qt_output.txt`、`f9_desktop_factory.log`）：用当前
   `ModbusUptimeWidget` 构建的联板测试程序连接 `192.168.123.100:502`：

   ```
   initial_connect_enabled=1 factory_enabled=0
   factory_enabled after 1094 ms
   dialog_present=1 ok_button=恢复出厂固件 default_is_cancel=1
   accepted_status=设备已接受恢复出厂固件请求，重启后由 Bootloader 恢复出厂固件；请重新连接确认 factory_enabled=0
   ```

   板端对应日志为 `factory firmware restore requested (generation 58)` →
   `factory restore requested (generation 58)` → `factory image queued ... crc=0x20BBB5DA`
   → `Release firmware success`。按钮在能力探测前禁用、确认对话框默认取消、受理后禁用。

4. **自动回滚**（`f3_rollback.log`）：经 TFTP 上传当前 head 派生的 HardFault 镜像
   `bad-0455ef4.rbl`：

   ```
   [I/bootstate] pending firmware detected; trial 1/3 (crc=0x8789E6E0)
   [I/Qboot] Release firmware success from download to app.
   [W/bootstate] boot trial 2/3; waiting for application confirmation
   [W/bootstate] boot trial 3/3; waiting for application confirmation
   [W/bootstate] unconfirmed firmware reached 3/3 trials; rolling back to factory
   [I/bootstate] factory image queued: raw=357360 pkg=294949 crc=0x20BBB5DA
   [I/Qboot] Release firmware success from download to app.
   12-24 03:16:05 I/bootstate: application confirmed (generation 43)
   ```

   失败镜像每次启动均在 `main()` 立即触发 HardFault，由 IWDG 复位；第 3 次试运行后
   自动恢复 `factory` 分区内的当前 head 镜像并成功确认。

## #78 旧设置不可信且无正式配置时的恢复

使用当前 head 派生的 `diag78b-0455ef4.rbl` 将 `cfg_v1_0`/`cfg_v1_1` 删除并把
`kv_blob_setting` 写为 12 B 全 `FF`，再经 TFTP 装载当前 head 应用镜像。

- **维护口 FC16 恢复**（`f4_modbus_recovery.log`）：启动日志出现
  `reset to default`、`parameter initialization incomplete` 和
  `legacy setting invalid; write full maintenance config`；恢复前 FC03 返回异常
  `04`（`83 04`）；FC16 写入完整九项 `(65,300,80,120,0,0,0,1,8)` 应答
  `10 01 10 00 09`，立即 FC03 读回一致（该板首次写入触发 FlashDB 回收，实测约
  19.8 s）；Modbus 重启后启动日志出现 `production configuration loaded`，FC03 读回
  仍为 `(65,300,80,120,0,0,0,1,8)`。
- **串口单字段恢复**（`f5_shell_recovery.log`、`f5_shell_set9.txt`、`f5_shell_set8.txt`）：
  再次破坏后，启动日志含 `legacy setting invalid; write full maintenance config`；
  `paras set bright 9` 返回 `Configuration saved; live update posted.`，FC03 读回亮度
  9（首次写入 GC 约 53.3 s）；`paras set bright 8` 返回同样成功（约 35.8 s），
  FC03 读回亮度 8；Modbus 重启后保持 8。
- 实板定位并修复：FlashDB 回收期间串口线程长时间占用最高优先级，`LogXfer` 周期事件
  队列被填满触发 QP `qf_port:510` 断言。`0455ef4` 将 shell 配置持久化期间临时降到
  `FLASH_MODBUS_THREAD_PRIORITY`（25），后续复测不再断言。

## #82 运行统计写入失败重试

使用 `diag82-0455ef4.rbl` 仅让首次 `kv_blob_running` 写入返回 `FDB_WRITE_ERR`
（`f6_pflash_retry.log`）：

```
[I/bootstate] pending firmware detected; trial 1/3 (crc=0x8541BB2E)
12-24 03:36:45 I/paras: reboot=344 rt=18174 ft=18152
INJECT82: fail first running write | ...
12-24 03:36:45 E/paras: wr kv_blob_running failed: 3
12-24 03:36:55 I/bootstate: application confirmed (generation 55)
```

`paras` 当时显示 `Reboot:345`（本次启动运行统计已合并）；随后恢复当前 head 应用，
`f7_restore_after_diag82.log` 中从 FlashDB 载入 `paras: reboot=345`，应用 `paras`
显示 `Reboot:346`，证明失败后 1 秒重试已把包含该次启动增量的 345 写入持久化，
未因首次失败静默丢失。`recover_running()` 锁忙/未初始化/读失败分支由主机回归覆盖。

## #83 畸形 CAN 帧发布固件日志

USBCAN-2E 通道 1 以 250 kbps 连续 12 次注入探测器 6 字节帧、探测器 9 字节帧与
BMS 7 字节帧（`f8_can_drop.log`）：

```
12-24 03:39:20 W/detector: CAN2 RX reject len=6 ide=1 rtr=0 type=0 length=1
12-24 03:39:20 W/detector: CAN1 RX reject len=6 ide=1 rtr=0 type=0 length=1
12-24 03:39:20 W/bms: CAN2 RX reject len=7 ide=1 rtr=0 type=0 length=1
```

发布固件（`DBG_LVL=DBG_INFO`）串口可见端口、长度、IDE、RTR 与计数；重复注入在
10 秒限流窗口内仅保留一条日志。未知端口回绝路径无法从 CAN 总线构造，由
`tests/firmware-reliability/can.c` 覆盖。

## 离线回归

- ARM GCC 10.3.1 release：应用 ROM `353840 B / 393120 B`（90.01%），RAM `84736 B / 128 KB`；
  Bootloader ROM `122164 B / 128 KB`（93.20%），RAM `32180 B / 128 KB`。
- `python -W error tests/firmware-reliability/run.py`、`tests/usb-host/run.py`、
  `tests/modbus/server_counters_test.py`、`tools/test_dev_tasks.py`、
  `tools/test_dev_guards.py`、`tools/test_release_assets.py`、`tests/tftp-policy`、
  `tests/firmware-core` 全部通过。
- `tests/modbus/config-shadow` 快速集（`shadow`、`flashdb`、`faults`、`commit`、`restart`）通过；
  1 MiB 长回归 `restart_full` 由 CI 执行。
- 桌面：`modbus_uptime_widget`、`modbus_config_widget`、`restart_protocol`、
  `restart_button`、`maintenance_ui`、`combo_style`、`desktop_ux` 均通过。
- PR CI 结果：见 PR #91 正文“最终 head/CI”。

## 未测项与限制

- 自动回滚触发使用 HardFault 后 IWDG 复位，未做真实电源掉电与电压/时序测量；
  用户环境无万用表/示波器。
- `recover_running()` 与维护口读取的真实锁竞争窗口未在实板注入，主机回归覆盖；
  实板验证的是写入失败后自动重试与持久化。
- 未知 CAN 端口拒绝仅主机覆盖；未知/损坏 `factory` 分区的恢复失败路径仅主机覆盖。
- Bootloader 自动回滚只覆盖应用启动崩溃复位循环，不覆盖 Bootloader 自身故障。
- 实板配置恢复后测试期间首次 FlashDB 回收耗时约 20–53 秒；后续写入恢复正常，但未在
  本 PR 调整 FlashDB 回收策略。
