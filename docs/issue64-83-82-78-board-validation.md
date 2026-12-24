# Issue #83/#82/#78/#64 实板验证记录（含复审修复复测）

2026-12-24，STM32F407ZE 控制板，RT-Thread 5.1.0。测试使用 J-Link（SWD 4000 kHz）、
COM5（115200 8N1）、维护口 `192.168.123.100:502`（PC `192.168.123.11/24`）和
USBCAN-2E-U 通道 1；执行器与真实灭火输出已隔离。验证对象为复审修复实现提交
`d7cd18a`（GCC 构建）；提交后的验证记录文档更新不改变固件源码与产物哈希。未修改
RT-Thread、FlashDB、QBoot 等第三方源码。

**结论**：复审 P1/P2/P3 修复及残余风险加固已完成主机回归、GCC + Keil 双目标构建，
并在最终 head 源码构建的固件上完成实板同版本复测与新旧 Bootloader/应用/factory
兼容矩阵测试；未做真实掉电时序等实验，未测项在文末如实列出。

## 版本与产物

| 项 | 值 / SHA-256 |
| --- | --- |
| 实现提交 | `d7cd18a` |
| GCC 应用 `rtthread.bin` | 358040 B，`cb8ac9c92ddcf064a8a74b5fdd580bd824ccafb033ecad78621bcf144a3d9533`（内含 1 处 `WIDETEMP_BOOT_CONFIRM_V1`） |
| GCC Bootloader `rtthread.bin` | 128284 B，`56a5a55f9032e4bcf576b346329c4912484c040bd9363d57b9218a2191047c34` |
| 当前 head 应用 RBL (`final-head.rbl`) | 295763 B，`f30b41d38bbf7b039f06a12a3e93e4f59f0462c8d768e233fc350fafe7f50025`，`pkg_crc=0x4F8FC1E7`，`raw=358040`，`pkg=295667` |
| 故障注入 RBL (`bad-final.rbl`，本地临时补丁 `main()` 执行 `udf #0`) | 274784 B，`fa70b04191e1def84bdd29da4b4dee17d859214e0cf6434d3f3cbac7141b4f8a`，`pkg_crc=0x0A4CAB99` |
| #82 写入失败诊断 RBL (`diag82-final.rbl`，本地临时补丁首次运行统计写入返回 `FDB_WRITE_ERR`) | 296181 B，`c787e9df0858271c1b5e040989a754587f6207fdd74fbb0d205f0b62a02d0c07`，`pkg_crc=0xE6ACE39B` |
| #78 配置破坏诊断 RBL (`diag78-final.rbl`，本地临时补丁导出 `corrupt78`) | 295867 B，`77abb7aeee3cac0a068deef64c15bfa1f0bce243c24adbb20ea20f65d96f4dbf`，`pkg_crc=0x65AD50BE` |
| 旧 Bootloader（刷前备份提取） | 131072 B，`aae7d80ac50e4879cf8ed6d379556994dd458e815d52fcf512f8da9ddeff5891`，`QBOOT_PRODUCT_VER=v1.00` |
| 旧应用 RBL (`good-0455ef4.rbl`) | 295045 B，`9b8252bb324ab03ad61a40f76f2d462ebc85ff902658ba6aa1e69c2785782e61`，无确认标记 |
| Keil 应用 / Bootloader 构建 | 应用 357472 B（`f387cb5b...`，含 1 处确认标记）；Bootloader 130384 B（`5730121f...`）；两者 Rebuild 均 `0 Error(s)` |
| 烧录校验 | J-Link `VerifyBin` 均 `Verify successful.` |

诊断 RBL 均为 `d7cd18a` 当前源码的本地临时未提交补丁，仅用于实板故障注入，不进入
仓库；原始串口日志、输出和镜像保存在本地 `build/board-issues/`，未纳入仓库。GCC
构建日志：应用 ROM `354520 B / 393120 B`（90.18%），RAM `84736 B / 128 KB`；Bootloader
ROM `126088 B / 131072 B`（96.20%），RAM `41396 B / 128 KB`。

## 新旧兼容矩阵复测（复审 P1-2 / P1-3）

1. **旧 Bootloader v1.00 + 新应用**（`g1_oldbl_newapp.log`、`g1_qt_oldbl_newapp_4s.txt`）：
   - 新应用串口启动告警：`Bootloader version below minimum; OTA rollback and factory
     restore require >= v1.1.0`，正常运行且 Modbus 可达。
   - 维护口查询/写入：`0x0310` 能力仍为 `03 02 00 01`；`0x0311` FC03 返回异常
     `83 02`，FC06 返回异常 `86 02`（未写状态）；随后 ping 仍通、设备未复位。
   - 更新后的 Qt 维护页测试程序（`qt_factory_check.exe`）连接后
     `initial_connect_enabled=1 factory_enabled=0`，等待 4 s 后
     `factory_disabled_after=4048 ms factory_enabled=0 state=在线，数据有效`，按钮保持禁用。
2. **新 Bootloader v1.1.0 + 旧应用/旧 factory**（`g3_newbl_oldapp.log`、
   `g4_newbl_oldfactory.log`、`g4_legacy_reboots.log`、`g25_legacy_upload.log`）：
   - 旧应用 RBL 经 `/download` 升级时，新 Bootloader 日志出现
     `download image has no boot-confirmation marker; skipping trial/rollback (legacy)`，
     随后 QBoot 正常释放旧应用；不置 `TRIAL`。
   - 将旧 RBL 写入 `/factory` 后，从旧应用 Modbus `0x0311` 发起恢复出厂：Bootloader 记录
     `factory restore: legacy image has no confirmation marker; not arming trial`、
     `factory image queued: raw=357360 pkg=294949 crc=0x20BBB5DA (legacy, confirmed)`，
     释放后运行旧应用且直接 `CONFIRMED`。
   - 连续 4 次 J-Link 复位（`g4_reset_1..4.log`，日志出现 4 次 `Qboot startup` /
     `Jump to application running`），均无 `TRIAL`、`pending firmware` 或回滚复制日志，
     旧应用正常联网并加载配置，未出现“每 3 次启动反复回滚”。

## #64 升级自确认、回滚与恢复出厂（新 Bootloader + 新应用）

1. **OTA 自确认**（`g5_final_ota_confirm.log`、`g5_boot2_confirm.log`）：
   `pending firmware detected; trial 1/3 (crc=0x4F8FC1E7)` → `Release firmware success`;
   运行满 10 秒后应用确认；下一次复位不再打印 trial 计数（状态已确认）。
2. **Modbus 恢复出厂**（`g6_factory_new.log`）：FC06 `0x0311=1` 应答原样返回；应用记录
   `factory firmware restore requested`，Bootloader 记录 `factory restore requested`、
   `factory image queued: raw=358040 pkg=295667 crc=0x4F8FC1E7`，释放后新应用
   `application confirmed (generation 67)`。
3. **Qt 上位机恢复出厂与目标地址**（`g24_qt_factory_output.txt`、`g24_qt_factory.log`）：
   连接后 `factory_enabled after 1094 ms`；确认框
   `dialog_present=1 target_in_dialog=1 ok_button=恢复出厂固件 default_is_cancel=1`；
   点击确认后 `accepted_status=设备已接受恢复出厂固件请求，重启后由 Bootloader
   恢复出厂固件；请重新连接确认 factory_enabled=0`。板端日志确认收到请求并排队恢复。
4. **自动回滚**（`g7_rollback_final.log`、`g7_tail.log`）：上传 `bad-final.rbl`
   (`crc=0x0A4CAB99`) 后：

   ```
   pending firmware detected; trial 1/3 (crc=0x0A4CAB99)
   boot trial 2/3; waiting for application confirmation
   boot trial 3/3; waiting for application confirmation
   unconfirmed firmware reached 3/3 trials; rolling back to factory
   rollback image queued: raw=358040 pkg=295667 crc=0x4F8FC1E7
   application confirmed (generation 72)
   ```

   坏镜像每次启动在 `main()` 触发 `usage fault: UNDEFINSTR` 后看门狗复位，第 3 次后
   自动复制 `factory` 中的当前 head 镜像并成功启动确认。

## #78 旧设置不可信 + 无正式配置时的恢复（含 P3-8 静态 shell 优先级）

使用 `diag78-final.rbl` 执行 `corrupt78` 删除 `cfg_v1_0/1` 并写入全 FF 旧设置；重启后
串口出现 `reset to default`、`parameter initialization incomplete`，FC03 维护配置读取
返回异常 `04`（`g19_after_corrupt_boot.log`）。

- **维护口 FC16 恢复**（`g13_modbus_recovery.log`）：写入完整九项
  `(65,300,80,120,0,0,0,1,8)`，FC16 应答 `10 01 10 00 09`，实测耗时约 20.1 s；立即 FC03
  返回忙 `06`，随后读回一致；串口出现 `bright->8%`。再次复位后启动日志含
  `production configuration loaded`，FC03 读回保持 `(65,300,80,120,0,0,0,1,8)`。
- **串口单字段恢复与长 FlashDB GC**（`g21_shell_set9.txt`、`g22_shell_set8.txt`、
  `g23_reboot_after_shell.log`）：再次破坏配置后，`paras set bright 9` 返回
  `Configuration saved; live update posted.`，FC03 读回亮度 9；`paras set bright 8` 同样
  成功，实测命令耗时约 35.9 s，FC03 读回亮度 8；复位后启动日志含
  `production configuration loaded`，FC03 保持亮度 8，`paras` 显示 `Bright:8%`。
- `rtconfig.h` 静态配置 `FINSH_THREAD_PRIORITY=25`；`paras_shell.c` 已移除运行时修改
  `current_priority` 的代码。长 GC 与复位期间未出现 `qf_port:510` 或断言；`help`、
  `paras` 等普通 shell 命令正常响应。

## #82 pflash 运行统计写入失败重试

使用 `diag82-final.rbl` 让首次 `kv_blob_running` 写入返回 `FDB_WRITE_ERR`
（`g9_diag82_final.log`）：

```
pending firmware detected; trial 1/3 (crc=0xE6ACE39B)
12-24 07:42:40 I/paras: reboot=356 rt=18408 ft=18386
INJECT82: fail first running write |
12-24 07:42:41 E/paras: wr kv_blob_running failed: 3
```

随后 `paras` 显示 `Reboot:357`；经后续启动加载链（`g12_final_after_corrupt.log` 打印
`reboot=358`）与最终状态 `paras` 显示 `Reboot:369`，证明失败后约 1 秒重试写入已持久化，
未因首次失败静默丢失本次启动增量。主机回归覆盖 dirty 保持、并发序列、锁忙、未初始化
数据库（`init_ok == false`）及读取失败分支。

## #83 畸形 CAN 帧发布固件日志

USBCAN-2E-U 通道 1 以 250 kbps 注入探测器 6/9 字节帧与 BMS 7 字节帧
（`g8_can83_final.log`）：

```
12-24 07:41:51 W/detector: CAN2 RX reject len=6 ide=1 rtr=0 type=0 length=1
12-24 07:41:51 W/detector: CAN1 RX reject len=6 ide=1 rtr=0 type=0 length=1
12-24 07:41:51 W/bms: CAN2 RX reject len=7 ide=1 rtr=0 type=0 length=1
```

BMS 仅 CAN2 注册过滤器、探测器 CAN1/CAN2 冗余；计数器饱和不再回绕由主机回归覆盖。

## 离线回归与构建

- ARM GCC 10.3.1 release：应用、Bootloader 均 `0 Error`。
- Keil MDK5：应用（AC6）与 Bootloader（AC5）`Rebuild` 均 `0 Error(s)`；Bootloader
  130384 B 小于 131072 B 分区限制；应用镜像确认标记已链接。
- `python -W error tests/usb-host/run.py`（含 Bootloader/应用 `boot_state` 主机测试、
  QuickLZ 真实解压、完整 RBL 校验、失败注入、旧镜像/兼容与 fail-closed 路径）通过。
- `python -W error tests/firmware-reliability/run.py`（含 `recover_running` 未初始化分支、
  CAN 饱和计数、shell 静态优先级与 Keil 工程清单守卫）通过。
- `python tests/modbus/server_counters_test.py`（直接驱动 MCU `serve_client()`，覆盖
  `0x0311` 能力/版本门控/维护套接字拒绝/非法值/持久化失败/应答失败仍复位）通过。
- `tools/test_dev_tasks.py`、`tools/test_dev_guards.py`、`tools/test_release_assets.py`
  通过；`tests/modbus/config-shadow`（含 1 MiB `restart_full`）、`tests/tftp-policy`、
  `tests/firmware-core` 全部通过。
- Qt：`modbus_uptime_protocol`、`modbus_uptime_widget`、`modbus_config_widget`、
  `widetemp_restart_protocol`、`widetemp_restart_button`、`maintenance_ui`、
  `combo_style`、`desktop_ux`、`mainwindow_settings` 测试通过；新增
  FactoryRestore 目标地址、拒绝/断连/超时用例通过。
- P3-7 行为保持范围内完成：双槽选择/代次等纯逻辑上移到 `shared/boot_state.h`，删除无
  调用者导出（`boot_state_read`、`boot_state_restore_factory`）；Modbus/Qt 重复状态机
  未做大改以免引入 UI/协议行为漂移。

## 未测项与限制

- 以下失败路径仅主机故障注入/单元测试覆盖，未在实板逐项注入：3/3 试运行时上传不同
  合法 download（P2-1）、状态下写入持续失败 fail-closed（P2-4）、raw CRC 错误 factory
  实板拒绝（P2-3）、factory 与失败镜像相同的回滚循环保护、单槽持续擦写失败回退另一
  槽、显式恢复瞬时 I/O 失败后保留请求重试（P3-6）、旧 Bootloader 下陈旧
  `FACTORY_RESTORE` 自动清理（P1-2）。
- 未做真实电源掉电时序、QBoot release 中途掉电、FlashDB 超过 60 秒 GC 或维护口
  3 秒 socket 超时边界实板测试；Qt 拒绝/断连/超时路径由主机回环测试覆盖。
- 自动回滚使用 `udf` 故障触发 HardFault + 看门狗复位，未模拟随机启动崩溃或 Bootloader
  自身故障。
- 实板验证使用 GCC 构建镜像；Keil 产物仅验证双目标构建与哈希/标记，未单独实板烧录。
- Bootloader 体积接近 128 KiB 上限（GCC 128284 B / Keil 130384 B），后续若继续增加
  Bootloader 代码需先评估空间。
