# Issue #83/#82/#78/#64 实板验证记录（复审保留范围）

2026-12-24，STM32F407ZE 控制板，RT-Thread 5.1.0。测试使用 J-Link（SWD 4000 kHz）、
COM5（115200 8N1）、维护口 `192.168.123.100:502`（PC `192.168.123.11/24`）和
USBCAN-2E-U 通道 1；执行器与真实灭火输出已隔离。验证对象为复审保留范围实现提交
`690f8da` 的 GCC 构建；后续提交仅修正主机 `modbus_config_widget` 无头测试稳定性并
更新本记录，不改变固件源码与产物哈希。未修改 RT-Thread、FlashDB、QBoot 等第三方源码。

**范围说明**：按用户最终决定，本次不处理 P1-2（旧 Bootloader 兼容/版本门控）、P1-3
（旧应用/旧 factory 确认标记与循环保护）、P3-7（共享代码重构与导出清理）；其余
P1-1、P2-1~P2-5、P3-1~P3-6、P3-8 及残余风险中可低风险处理项（factory 长度前置校验、
应用确认写重试、单槽失败回退/日志）已实现并验证。上列三项按用户决定不处理，不计为
未解决项。

**结论**：保留范围内四项 issue 关键路径均已在最终源码构建固件上完成同版本实板复测；
未逐项实板注入的失败路径由主机回归/故障注入覆盖并在文末如实列出。

## 版本与产物

| 项 | 值 / SHA-256 |
| --- | --- |
| 实现提交 | `690f8da`（PR 最终 head 仅追加主机测试与文档提交） |
| GCC 应用 `rtthread.bin` | 357632 B，`8c304d800a2f010d6a66edd7c92999b40a35647c44f8ad3367602f78179e5139` |
| GCC Bootloader `rtthread.bin` | 127536 B，`2248782dfc67409fc55b4a9e2fbdf2bdc8ace46b989e554dd10b37f77e2a191c` |
| 应用 RBL (`final-retained.rbl`) | 295289 B，`32021e2ad700b26a3ce0f6cf66980340795e4eeccc74d23285a00a9543442b66`，`pkg_crc=0xED9598CC`，`raw=357632`，`pkg=295193` |
| 故障注入 RBL (`bad-retained.rbl`，本地临时补丁 `main()` 执行 `udf #0`) | 274534 B，`366bfa4616eb25de617a64f2d7288ec5a8dc811525225191a28765f5f7bf0b11`，`pkg_crc=0x3DB93B9F` |
| #82 写入失败诊断 RBL (`diag82-retained.rbl`，本地临时补丁首次运行统计写入返回 `FDB_WRITE_ERR`) | 295518 B，`2c9d948cbb1317bf97acb206e00e2d8eea42cd1d8ff5eded8fccdefb82ea755e`，`pkg_crc=0xE41DD9CD` |
| #78 配置破坏诊断 RBL (`diag78-retained.rbl`，本地临时补丁导出 `corrupt78`) | 295565 B，`93c357f2a2ead00c56103234a57017e2a2bd799294d6b4a4ddc78930758f3065`，`pkg_crc=0x8F1D00A0` |
| Keil 应用 / Bootloader 构建 | 应用 356968 B（`70d4d0f584d8444efe9f54b33a6c2498ad68b38fa5cf87f73f181f4f2e6d9f94`）；Bootloader 129508 B（`7fbb2fd8176d31b81a816f1188c2b014258dba63329c842aa98e548935c0321f`）；两者 Rebuild 均 `0 Error(s)` |
| 烧录校验 | J-Link `VerifyBin` 应用 `0x08020000`、Bootloader `0x08000000` 均 `Verify successful.` |

诊断 RBL 均为保留范围最终源码的本地临时未提交补丁，仅用于实板故障注入，不进入仓库；
原始串口日志、输出和镜像保存在本地 `build/board-issues/`，未纳入仓库。GCC 构建日志：
应用 ROM `354112 B / 393120 B`（90.08%），RAM `84736 B / 128 KB`；Bootloader ROM
`125340 B / 131072 B`（95.63%），RAM `41396 B / 128 KB`。

## #64 升级自确认、自动回滚与恢复出厂（同版本最终固件）

1. **OTA 自确认**（`r1_final_ota.log`、`r17_final_confirmed_boot.log`）：经 TFTP 上传
   `final-retained.rbl` 到 `/download/`，Bootloader 记录
   `pending firmware detected; trial 1/3 (crc=0xED9598CC)` → `Release firmware success`；
   运行满延时后应用确认，后续复位不再递增 trial 计数。
2. **Modbus 恢复出厂**（`r2_factory_final.log`）：FC06 `0x0311=1` 原样应答；应用记录
   `factory firmware restore requested` (generation 93)，Bootloader 记录
   `factory restore requested`、`factory image queued: raw=357632 pkg=295193 crc=0xED9598CC`，
   释放后新应用 `application confirmed (generation 95)`。
3. **Qt 上位机恢复出厂与目标地址**（`r16_qt_output.txt`、`r16_qt_factory.log`）：
   连接后 `factory_enabled after 1087 ms`；确认框
   `dialog_present=1 target_in_dialog=1 ok_button=恢复出厂固件 default_is_cancel=1`；
   点击确认后 `accepted_status=设备已接受恢复出厂固件请求，重启后由 Bootloader
   恢复出厂固件；请重新连接确认 factory_enabled=0`。板端日志确认触发 factory 恢复、
   排队最终镜像并释放；随后复位检查无 trial 递增且配置保持。
4. **自动回滚**（`r3_rollback_final.log`）：经 TFTP 上传 `bad-retained.rbl`
   (`crc=0x3DB93B9F`)：

   ```
   pending firmware detected; trial 1/3 (crc=0x3DB93B9F)
   boot trial 2/3; waiting for application confirmation
   boot trial 3/3; waiting for application confirmation
   unconfirmed firmware reached 3/3 trials; rolling back to factory
   rollback image queued: raw=357632 pkg=295193 crc=0xED9598CC
   Release firmware success from download to app.
   application confirmed (generation 100)
   ```

   坏镜像每次启动在 `main()` 触发 `usage fault: UNDEFINSTR` 后看门狗复位，第 3 次后
   自动复制 `factory` 中的最终镜像并成功启动确认。

## #78 旧设置不可信 + 无正式配置时的恢复（含 P3-8 静态 shell 优先级）

使用 `diag78-retained.rbl` 执行 `corrupt78` 删除 `cfg_v1_0/1` 并写入全 FF 旧设置；上传
最终应用后启动日志含 `reset to default`、`parameter initialization incomplete`，FC03
维护配置读取返回异常 `04`。

- **维护口 FC16 恢复**（`r9_modbus_recovery.log`、`r10b_reboot_fc16.log`）：写入完整九项
  `(65,300,80,120,0,0,0,1,8)`，FC16 应答 `10 01 10 00 09`，实测约 19.8 s；读回一致并出现
  `bright->8%`；复位后启动日志含 `production configuration loaded`，FC03 读回保持
  `(65,300,80,120,0,0,0,1,8)`。
- **串口单字段恢复与长 FlashDB GC**（`r7_corrupt78.txt`、`r12_corrupt78.txt`、
  `r13_shell_set9.txt`、`r14_shell_set8.txt`、`r15_final_boot.log`）：破坏配置后，`paras set bright 9`
  返回 `Configuration saved; live update posted.`（实测 53.4 s），FC03 读回亮度 9；
  `paras set bright 8` 同样成功（实测 35.8 s），FC03 读回亮度 8；`help` 等普通 shell
  命令正常。复位后启动日志含 `production configuration loaded`，FC03 读回亮度 8。
- `lince_FireExitingGuisherController/rtconfig.h` 静态配置
  `FINSH_THREAD_PRIORITY=25`，`paras_shell.c` 不再运行时修改 `current_priority`；长 GC
  与复位期间未出现 `qf_port:510` 或断言。

## #82 pflash 运行统计写入失败重试

使用 `diag82-retained.rbl` 让首次 `kv_blob_running` 写入返回 `FDB_WRITE_ERR`
（`r5_diag82.log`、`r6_after_diag82.log`）：

```
pending firmware detected; trial 1/3 (crc=0xE41DD9CD)
12-24 09:28:24 I/paras: reboot=376 rt=18493 ft=18471
INJECT82: fail first running write |
12-24 09:28:24 E/paras: wr kv_blob_running failed: 3
```

随后恢复最终应用镜像，重启日志从 FlashDB 载入 `reboot=377`（`r6_after_diag82.log`），
证明失败后约 1 秒重试已把本次启动增量持久化，未因首次失败静默丢失。主机回归另覆盖
dirty 保持、并发序列、锁忙、未初始化数据库（`init_ok == false`）及读取失败分支。

## #83 畸形 CAN 帧发布固件日志

USBCAN-2E-U 通道 1 以 250 kbps 注入探测器 6/9 字节帧与 BMS 7 字节帧（`r4_can83.log`）：

```
12-24 09:27:26 W/detector: CAN1 RX reject len=6 ide=1 rtr=0 type=0 length=1
12-24 09:27:26 W/detector: CAN2 RX reject len=6 ide=1 rtr=0 type=0 length=1
12-24 09:27:26 W/bms: CAN2 RX reject len=7 ide=1 rtr=0 type=0 length=1
```

BMS 仅 CAN2 注册过滤器、探测器 CAN1/CAN2 冗余；计数器饱和不再回绕由主机回归覆盖。

## 离线回归与构建

- ARM GCC 10.3.1 release：应用、Bootloader 均构建成功；Keil MDK5 应用（AC6）与
  Bootloader（AC5）`Rebuild` 均 `0 Error(s)`（Bootloader 129508 B < 131072 B）。
- `python -W error tests/usb-host/run.py`（Bootloader/应用 `boot_state`、真实 QuickLZ 解压、
  完整 RBL 校验、FAL 故障注入、P2-1 新 download 保护、P2-4/P3-6 失败路径）通过。
- `python -W error tests/firmware-reliability/run.py`（`recover_running` 未初始化分支、CAN
  饱和计数、shell 静态优先级与 Keil 工程清单守卫）通过。
- `python tests/modbus/server_counters_test.py`（直接驱动 MCU `serve_client()`，覆盖
  `0x0311` 能力/维护门控/非法值/持久化失败/发送失败仍复位）通过。
- `tools/test_dev_tasks.py`、`tools/test_dev_guards.py`、`tools/test_release_assets.py`
  通过；`tests/modbus/config-shadow`（含 1 MiB `restart_full`）、`tests/tftp-policy`、
  `tests/firmware-core` 通过。
- Qt：`modbus_uptime_protocol`、`modbus_uptime_widget`、`modbus_config_widget`、
  `widetemp_restart_protocol`、`widetemp_restart_button`、`maintenance_ui`、`combo_style`、
  `desktop_ux`、`mainwindow_settings` 通过；新增 FactoryRestore 目标地址、拒绝/断连/
  超时用例通过。`modbus_config_widget` 的 Windows CI 间歇性挂起已定位为无头环境下
  `QFileDialog` 复用目录时 `selectFile()` 后未等待 `selectedFiles()`；已改用文件名编辑框
  驱动、轮询至选择可见后再 accept，并加入模态 watchdog 与 CTest 120 秒超时。
- P3-7 按要求未做共享逻辑重构与导出清理；保留各模块独立实现。

## 未测项与限制

- 以下失败路径仅主机故障注入/单元测试覆盖，未在实板逐项注入：3/3 试运行时上传不同
  合法 download（P2-1）、状态持久化持续失败 fail-closed（P2-4）、raw CRC 错误 factory
  实板拒绝（P2-3）、单槽持续擦写失败回退另一槽、显式恢复瞬时 I/O 失败保留请求重试
  （P3-6）、应用确认写失败重试。
- 未做真实电源掉电时序、QBoot release 中途掉电、FlashDB 超过 60 秒 GC 或维护口
  3 秒超时边界实板测试；Qt 拒绝/断连/超时路径由主机回环测试覆盖。
- 自动回滚使用 `udf` 故障触发 HardFault + 看门狗复位，未模拟随机启动崩溃或 Bootloader
  自身故障。
- 实板验证使用 GCC 构建镜像；Keil 产物完成双目标构建与哈希检查，未单独实板烧录。
- 按用户最终决定，P1-2、P1-3、P3-7 未处理（无旧 Bootloader/旧应用/旧 factory 上线
  场景，且不进行共享代码重构）。
