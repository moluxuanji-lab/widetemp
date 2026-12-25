# Issue #83/#82/#78/#64 实板验证记录（复审保留范围）

## PR #92 复审 P2 #3/#5 与 P3 #8 修复（2026-12-25，`48d3eae`）

本轮在 `648fab9` 基础上修复最新复审提出的问题并提交为 `48d3eae`；后续 `43accd6`
仅为两个 USB 主机测试补充 `<limits.h>`。实板条件继续为 STM32F407ZE、J-Link SWD
4000 kHz、COM5 115200 8N1、维护口 `192.168.123.100:502`，执行器和真实灭火输出隔离。
日志与临时产物位于 `build/board-issues/review3-board/`。

| 产物 | 字节 | SHA-256 |
| --- | ---: | --- |
| GCC 应用 `app-gcc.bin` | 359424 | `8cd73310b2fd415ffa1ec8b7f8ff09a56df370016d208431d3a2386301592b71` |
| GCC Bootloader `boot-gcc.bin` | 128500 | `978b8664916747db2aaa25dcedf978b6551149506b7290d653af638185775388` |
| OTA `review3.rbl` | 296928 | `ef260e169f4383456ad3e5a758038849be12eabe16c2d633543111eff939dd82` |
| U 盘损坏候选 `badraw-review3.rbl` | 296928 | `484a83233f9a55c41cfa89151cabc42cf0ac2467f26485eb0aeb3792e0154d49` |
| Keil 应用 `app-keil.bin` | 359096 | `a36f619ba19745d3a7309bb6628b9ef94bea8a43b7df6fc1e68173bc6a5c3021` |
| Keil Bootloader `boot-keil.bin` | 130468 | `02b88aa246cd8b75a5ce4d01e788f9c14a37d9e490de8db6412845d192bc7625` |

- **#3 完整校验前置**。`fw_load()` 现在在擦除 `download` 前调用通用
  `boot_image_validate_reader()`，完成 RBL 头、包 CRC、QuickLZ 解压、`raw_size` 与
  `raw_crc` 校验。新增 `tests/usb-host/run.py::storage_validation` 用真实 `fw_load()`、
  真实 QuickLZ 和模拟 U 盘文件，先放入一份有效当前 trial 镜像，再尝试 `raw_crc` 损坏与
  QuickLZ 损坏但头部/包 CRC 合法的候选；修复前测试在成功擦写后失败，修复后两个候选均在
  擦除前被拒绝，原镜像字节保持不变且再次完整校验通过。既有 `storage` 事件覆盖解压、raw size、
  raw CRC 失败时 `erases=0,writes=0`。`boot_state` 全量分区校验用例通过。
- **#3 物理 U 盘实板验证**。FAT32 U 盘根目录 `/app/badraw-review3.rbl` 的头部 CRC 与
  包 CRC 合法、`raw_crc` 损坏。板卡先通过 TFTP 进入 trial 1/3（`crc=0x1FBC2E3E`），
  插入 U 盘后复位。`usb-physical-trial2.log` 记录 U 盘识别（3.767 GiB）、
  `boot trial 2/3`、`Scanning /app`、`Found: /app/badraw-review3.rbl`、
  `image check: raw CRC mismatch`、
  `Rejected firmware (decompressed raw CRC-32 mismatch)`、
  `Firmware load FAILED: /app/badraw-review3.rbl; skipping without modifying file`、
  `All 1 .rbl candidates in /app failed validation`，随后继续启动原 `diag-noconfirm`
  应用（`reboot=542`），证明原有效 `download` 未被擦除。恢复 clean GCC 内部镜像后再次
  启动，U 盘候选仍被拒绝并启动 clean 应用（`reboot=543`，
  `usb-test-restore-boot-serial.log`）。上传 `review3.rbl` 后候选再次被拒绝，clean 镜像
  完成 trial 1/3、释放并确认 generation 253（`usb-test-final-confirm.log`、`reboot=544`）。
- **#5 破坏性操作互斥**。`ModbusUptimeWidget` 在任一重启或恢复出厂请求等待应答期间禁用另一
  按钮并拒绝排队。新增 Qt 回环数据驱动回归覆盖 `restart` 与 `factory-restore` 两个方向：
  修复前 `!factory->isEnabled()` / `!restart->isEnabled()` 失败，修复后两项通过，第二操作
  无确认框、无 FC06 发送。既有 `widetemp_restart_button`、`modbus_uptime_widget`、
  `modbus_config_widget` 单独重跑均通过。另以 `QT_QPA_PLATFORM=windows` 运行真实
  `ModbusUptimeWidget` 图形界面并连接实板：重启确认后
  `restart_pending_factory_disabled=1`、`factory_click_no_dialog=1`，板卡真实重启并重连；
  恢复出厂确认后 `factory_pending_restart_disabled=1`、`restart_click_no_dialog=1`，
  板卡真实执行恢复出厂。日志为 `real-ui/build/real-board-gui.log`，打印
  `real board Qt GUI mutual exclusion passed`，同目录保留三张 GUI 截图。测试后重新烧录
  当前 GCC 双镜像并通过 `VerifyBin`。
- **#8 魔数落盘字节**。两份 `applications/boot_state.h` 与设计文档明确写明 `0x57544253`
  落盘字节为 `53 42 54 57`（ASCII `SBTW`），不再使用易误解的 `WTBS + 小端` 表述。实板
  `fal read` 的槽 0/1 首四字节均为 `53 42 54 57`，与文档一致。
- **构建**。GCC 应用/Bootloader 全量重建通过，ELF/BIN 配对和应用 PVD 向量
  `0x0802ce9d` 通过；Keil 应用 `0 Error(s), 0 Warning(s)`；Keil Bootloader
  `0 Error(s), 96 Warning(s)`，均为既有第三方 QBoot/RT-Thread/QuickLZ 警告。
- **GCC OTA**。烧录后的 GCC 干净启动显示 Bootloader 构建时间 `Dec 25 2026 10:55:56`、
  应用 `10:55:28`，配置和能力正常。上传 `review3.rbl` 后记录
  `RBL valid`、`pending firmware detected; trial 1/3 (crc=0x0D245AFD)`、
  `Release firmware success from download to app.`，`reboot=528`，应用确认 generation 239。
  见 `gcc-ota.log`、`gcc-clean-boot.log`、`final-config.txt`、`final-capability.txt`。
- **P2 3/3 回归**。再次上传 `diag-noconfirm.rbl` 进入 trial 1/3（crc=`0x1FBC2E3E`），
  连续复位记录 `boot trial 2/3`（`reboot=530`）和 `boot trial 3/3`（`reboot=531`）。
  在 3/3 上传 `review3.rbl`，记录
  `Valid pending download image selected; skipping USB OTA scan`、新镜像 trial 1/3、
  释放、`reboot=532` 和确认 generation 244。见 `p2-trial1.log`、`p2-trial2.log`、
  `p2-trial3.log`、`p2-pending-selected.log`。
- **Keil 双镜像**。烧录并 `VerifyBin` 当前 Keil Bootloader/应用后启动，日志显示
  Bootloader `Dec 25 2026 10:58:29`、应用 `10:57:31`、`reboot=533`，FC03 九项与两项
  维护能力正常。见 `keil-clean-boot.log`、`keil-config.txt`、`keil-capability.txt`。
- **最终恢复与板态**。恢复 GCC 当前修复双镜像并复位，`reboot=534`，配置和两项能力正常；
  J-Link 对 Bootloader/应用再次 `VerifyBin` 均成功。启动槽 0 为 trial 1/3 generation 243，
  槽 1 为 confirmed generation 244，最新槽已确认。见 `final-gcc-boot.log`、
  `final-verify.log`、`final-config.txt`、`final-state.txt`。
- **物理 U 盘与真实 GUI 测试后的最终恢复**。物理 U 盘测试和真实 GUI 恢复出厂后，重新
  烧录当前 GCC Bootloader/应用并通过 J-Link `VerifyBin`；最终 clean 应用为
  `Dec 25 2026 10:55:28`，`reboot=544`，FC03 九项仍为
  `(65,300,80,120,0,0,0,1,8)`，`0x0310`/`0x0311` 能力均为 1。启动槽 0 为 confirmed
  generation 253，槽 1 为 trial 1/3 generation 252，最新槽已确认。见
  `post-usb-final-verify.log`、`post-usb-final-config.txt`、`post-usb-final-state.txt`。

#3 的损坏物理 U 盘路径和 #5 的真实 Qt 图形界面连接实板路径均已完成。未重复真实掉电、
看门狗、SPI NOR 瞬间掉电或 20 秒存储阻塞注入；这些路径未被本次改动修改。一次 Qt 全套
复跑中既有 `modbus_config_widget` 在异步读取等待点失败，单独重跑通过；该测试与本次改动
文件无交集。

## PR #92 最新提交实板验证（2026-12-25，`8ab8bd1`）

基于当前 PR head `8ab8bd1b0981f28ac44f669aef2695fba85616d3` 的干净产物，在
STM32F407ZE 隔离台架完成实板复测。台架条件为 J-Link SWD 4000 kHz、COM5
115200 8N1、维护口 `192.168.123.100:502`；执行器和真实灭火输出保持隔离。
日志与临时测试产物位于 `build/board-issues/head-8ab8bd1/`。

| 干净产物 | 字节 | SHA-256 |
| --- | ---: | --- |
| GCC 应用 | 359424 | `1248a9c69546f4a008f76a4252ed313a734fa08771fabdb977e45c1312736503` |
| GCC Bootloader | 128204 | `135a8e4ddd7cc1ff6a3fe7b6c5e0f057fd4a035c09c491e9dd92a0006c45e9d8` |
| GCC OTA `8ab8bd1.rbl` | 296928 | `886f30a4abe9368da85c1f101043dc8e9e99d60308177fc3fa1c0bb00ebc92de` |
| Keil 应用 | 359096 | `3a2fd0ccfefb8b33e716f02d4f8752255a055874486b879aedfda1b1deeb8e5c` |
| Keil Bootloader | 130156 | `c939f1f69e3b8bfcfb1f90c42c7179a78358ac3dbd2e8c139da3b24e97695168` |

- **GCC 干净启动**：ELF/BIN 配对和 PVD 向量检查通过（`PVD_IRQHandler T`，
  `0x0802ce9d`）。J-Link `VerifyBin` 后启动读出 Bootloader 构建时间
  `Dec 25 2026 09:17:35`、应用 `09:17:15`，`reboot=519`，加载正式配置且没有新的
  CRC 告警。FC03 九项为 `(65,300,80,120,0,0,0,1,8)`，`0x0310`/`0x0311` 能力均为 1。
  见 `gcc-clean-boot.log`、`gcc-clean-config.txt`、`gcc-clean-capability.txt`。
- **GCC OTA 自确认**：上传 `8ab8bd1.rbl` 后 Bootloader 记录
  `pending firmware detected; trial 1/3 (crc=0xC49A1DDC)` 和
  `Release firmware success from download to app.`，启动 `reboot=520`。读回最新槽为
  confirmed、generation 232，应用版本与 GCC 当前提交一致；九项配置和两项能力保持不变。
  见 `gcc-ota.log`、`gcc-ota-state.txt`、`gcc-ota-config.txt`。
- **Keil 双镜像启动**：Keil AXF/BIN 分别配对后，J-Link `VerifyBin` 烧录 Bootloader 和应用；
  启动读出 Bootloader 构建时间 `Dec 25 2026 08:56:13`、应用 `08:55:26`，`reboot=521`，
  正常加载配置，FC03 九项和两项维护能力一致。见 `keil-clean-boot.log`、`keil-version.txt`。
- **P2 专项：trial 3/3 保留合法待升级镜像**。上传不确认的合法 `diag-noconfirm.rbl` 进入
  trial 1/3（`crc=0x1FBC2E3E`），连续复位后 `p2-trial3.log` 记录
  `boot trial 3/3; waiting for application confirmation`。在 3/3 应用运行期间上传
  `8ab8bd1.rbl`，Bootloader 依次记录：
  `unconfirmed firmware reached 3/3 trials; rolling back to factory`、
  `new valid download image differs from failed trial; skipping factory rollback`、
  `Valid pending download image selected; skipping USB OTA scan`、
  `pending firmware detected; trial 1/3 (crc=0xC49A1DDC)`、`Release firmware success from download to app.`。
  新镜像启动 `reboot=526`，运行后确认 generation 237。见 `p2-trial1.log`、
  `p2-trial3.log`、`p2-pending-selected.log`。
- **P2 覆盖边界**：本轮 P2 实板场景未插入物理 U 盘；实板确认 3/3 已识别合法待升级镜像时
  进入新的跳过 USB 扫描分支，不再等待挂载或调用候选加载。U 盘内旧失败/损坏候选不得覆盖
  `download` 的组合由 `tests/usb-host/run.py` 的主机回归覆盖。
- **最终恢复与板态**：最终板内为 GCC `8ab8bd1` Bootloader 与应用，J-Link `VerifyBin`
  两项均成功；FC03 仍为 `(65,300,80,120,0,0,0,1,8)`，两项维护能力均为 1，最新启动槽为
  confirmed、generation 237。见 `final-verify.log`、`final-config.txt`、
  `final-capability.txt`、`final-state.txt`。

本轮未重复真实掉电、看门狗复位、SPI NOR 编程/擦除瞬间掉电或 20 秒存储阻塞注入；这些
路径未被 `8ab8bd1` 的 OTA 状态分流和头文件内联修改。台架仍保留既有旧设置初始化告警和
故障字 `0x8003`，随后正常加载正式配置，不改变历史限制。

## PR #92 第三轮复审修复（2026-12-24，本地）

基于 `a8dd579` 工作树，包含上一轮未提交修复。本轮记录优先于下文早期行为描述。
原始日志与临时测试产物在 `build/board-issues/review92b/`。未更新远程分支或 CI。

| 干净镜像 | 字节 | SHA-256 |
| --- | ---: | --- |
| GCC 应用 | 359424 | `a00d1213d99e7328aa88ad60a28f81d338fab66d4ce80e92b3645afd1515465c` |
| GCC Bootloader | 128112 | `e6b6c0d0ad0a2660b891634875ad4253c33b7b7520655ad520952b8385400c60` |
| Keil 应用 | 359096 | `75eeab19334f1ab9b213c48ba0a99f14a7c23b6e2a1b7d223414c13b933bd8cb` |
| Keil Bootloader | 130056 | `41f7cac875be8237e95bce586538e5caae9db9b5c7d382a9bacae3b39525ed44` |

- **#1 启动槽损坏**。应用与 Bootloader 的临时诊断版本仅对指定时间戳的 TRIAL 1/3
  在双读后翻转 RAM 副本的 CRC 位，未直接损坏 NOR。诊断 OTA 的包 CRC 为 `0x35E4056C`。
  旧 CONFIRMED 对应不同镜像，应用三次确认均被拒绝。复位后 Bootloader 完整重验已释放镜像，
  重建 2/3 并启动，应用确认 generation 226。见 `damaged.log`、`timer-gcc.log`。
  主机另测损坏载荷、状态持久化失败、无有效槽和重建后继续至 3/3 自动回滚。
- **#2 FinSH 定时器启动失败**。临时诊断版本在 shell 线程模拟启动返回错误。
  GCC 和 Keil 均在发出 reboot 后打印注入标记、进入 QBoot 并在下次启动报告强制复位，
  启动计数分别为 505 → 506 和 507 → 508。见 `timer-gcc.log`、`timer-keil.log`。
- **#3 OTA 排队互斥**。下载校验成功并打印复位提示后等待约 130 ms，再发送 FC06
  `0x0311=1`，实板返回 `86 06`，随后仍启动原 OTA 的 1/3。见 `ota-start.log`、
  `ota-busy.log`、`damaged.log`。主机确认恢复回调调用数为 0，原复位预留仍有效。
- **#5 恢复出厂重试**。Qt 回环模拟同一连接依次返回异常 04、06 和成功应答。
  每次拒绝后重新探测，须再次人工确认才写入。断线结果未知、自动重连专项测试均通过。
  未用真实设备执行这组三次 Qt 点击。见 `qt-review.txt`。
- **本地回归**。USB、应用启动状态、固件可靠性、Modbus 服务端均通过，Qt CTest 7/7，
  TFTP 策略 1/1。GCC ELF、Keil AXF 与各自 BIN 配对通过，PVD 向量 `0x0802ce9d`。
  诊断补丁已移除，重建后与干净产物匹配。
- **最终台架**。Keil 干净双镜像校验后启动 509，FinSH 正常重启 510。恢复 GCC 双镜像并经
  J-Link VerifyBin 校验。干净 OTA `clean.rbl` 包 CRC `0x3DA1376F`，进入 1/3 后确认
  generation 228，启动日志 `reboot=512`，FC03 九项为 `(65,300,80,120,0,0,0,1,8)`，
  两项维护能力均为 1。见 `keil-normal.log`、`clean-start.log`、`clean-ota.log`。
  台架仍有既有旧设置初始化告警，随后加载正式配置。本轮未重复物理断电。

## PR #92 第二轮复审修复（2026-12-24，本地）

基于 `a8dd579` 的未提交修复。下文早期 CI、单槽回退覆盖和无效载荷交由 QBoot 拒绝的
记录仅作历史对照。以下证据来自同一隔离台架，本地目录为 `build/board-issues/review92/`。

| 实测产物 | 字节 | SHA-256 |
| --- | ---: | --- |
| GCC 应用 | 359328 | `bb8d5e999be9a30250817f0bba069d349764b8c35bf1f2f87b9dc8b8fb2a9a8d` |
| GCC Bootloader | 127920 | `ecadbcc471b5c2b5793975f7b3e09b6469080ec843ff46028e15809c3c8878b0` |
| GCC final.rbl | 296842 | `ee25a36c4db7de406b3be04884733e6ef688d96c82b73c92645a07ec85896426` |
| Keil 应用 | 358960 | `868b5c6e5e4617906f680b4a272b1e983816841d7d37666a2dedb5125b08ac0e` |
| Keil Bootloader | 129900 | `a9625b5d752938cd66a00336128894964a36deda0f17c73ce80238a805602917` |

- **#1 回滚失败**。已核对既有崩溃镜像 `diag-bad.rbl` 的 SHA-256。临时 Bootloader 在
  3/3 校验 factory 时注入读 I/O 失败。三次 usage fault 后连续两次保留 3/3、阻止跳转、
  延时 3000 ms 复位，期间无应用启动或确认。用 J-Link 恢复干净 Bootloader 后自动回滚
  到 `crc=0x9B1B8A69` 并确认 generation 224。见 `inject-block.log`、`recovered.log`。
  注入修改已撤销，重建 Bootloader 哈希一致。永久 NOR 故障可能导致持续复位，需维修。
- **#2 镜像校验**。`final-badraw.log` 中 raw CRC 错误在进入 QBoot 释放前被拦截，
  原应用启动并加载配置。合法 `final.rbl` 通过 TFTP 后试运行 1/3 并确认 generation 219
  （`valid.log`）。前一轮本地构建另测了 Modbus 出厂恢复，generation 215 → 217。
- **#8 复位互斥**。收到 factory 擦除开始日志后，维护口 FC06 重启和恢复出厂均返回
  `86 06`，FinSH reboot 输出忙。随后擦写、校验完成，未复位，恢复镜像用于上述回滚。
  见 `final-transfer.log`、`final-factory.log`。本轮未重复 20 秒阻塞或物理断电。
- **构建及板卡恢复**。GCC ELF 和 Keil AXF 分别通过 BIN 配对，GCC PVD 向量为
  `0x0802ce3d`。Keil 双镜像 VerifyBin 通过，启动和 FinSH 重启读出 502、503。
  恢复 GCC 双镜像并 VerifyBin，启动初期 FC03 曾返回忙，5 秒后九项配置为
  `(65,300,80,120,0,0,0,1,8)`，两项能力均为 1，FinSH paras 显示 Reboot 504。
  台架仍有既有旧参数初始化告警和系统故障提示。
- **主机回归**。`tests/usb-host/run.py` 覆盖 #1、#2、#5、#6 的镜像长度偏大/偏小、
  QuickLZ 格式、释放标记、双槽写入失败、读缓冲区未填充、回读损坏及确认重试耗尽。
  `tests/firmware-reliability/run.py` 覆盖 #3、#8 的延迟恢复后首次写失败重试、复位
  截止时间、事件投递失败与 FinSH 包装。`server_counters_test.py` 验证忙响应不写恢复
  请求。以上均通过。TFTP 策略 1/1，Qt CTest 7/7，含 #4、#9、#10 的自动重连、
  取消处理、目标切换、重复点击、异常响应和能力值 0、2。双槽故障和延迟恢复组合仅在主机注入。

## 受控复位同步修复与 5 秒上限（2026-12-24）

本节记录受控复位同步修复、FlashDB CRC 损坏定位与 5 秒上限实现。基线提交为 `3ffa0cd`，
base 为 `f0f08b082eb9e11c5806543033ea478987d5ff26`；后文为修复前的验证记录。修复后的
最终提交 CI、产物哈希与实板复测记录见下文“5 秒上限最终实板复测”。

台架使用 STM32F407ZE、J-Link SWD 4000 kHz、COM5 115200 8N1、维护口
`192.168.123.100:502`，执行器和灭火输出隔离。Bootloader 沿用已验证的 GCC 构建。
本轮新增日志位于本地 `build/board-issues/final-5s-gcc/` 和
`build/board-issues/final-5s-keil/`，较早的同步/GC 记录位于
`build/board-issues/sync92/`。诊断代码仅在故障注入构建中使用，已移除。

| 实测产物 | 字节 | SHA-256 |
| --- | ---: | --- |
| GCC 10.3.1 应用 app.bin | 358128 | `147db955fdd5bd8e950402216253be109fe4cf99affad38dc732fa6472f667c8` |
| GCC Bootloader ../final-head-gcc/bootloader.bin | 127536 | `05f2a0fd1ad92be118c892c82283fe01e26cf712adb820d628bb56d9feb5a38c` |
| sync92.rbl，pkg_crc=0x892D95E2 | 295900 | `a599fd41c0b176b9c82117ca33ebe985d2c9ec699091c20b3a772a6ba85e7859` |
| 故障注入应用 diag.bin | 358440 | `a87126f9b9088dc0f366dd314746c43a666c6a75a89bec01fb65508ec26f14ac` |
| Keil AC6 应用 build/keil/Obj/rtthread.bin | 357496 | `ff02b2ff7ae75b8673df0347100396d0de585d0acfa534429915831f9e1e6fce` |

### 复现和验收方法

`tests/modbus/config-shadow/restart_test.py` 的 running-cut 场景通过仓库 FlashDB
文件后端在写完键名后退出，复现旧版 63 字节异常记录，连续两次重开均恢复旧值。
旧记录的字节、时间线和原因分析见后文 #82。

以下诊断结果来自加入 5 秒上限前的同步修复构建，作为写入同步与 CRC 复现基线；加入
5 秒上限后的最终构建复测见下文。诊断构建临时包装 `_fdb_flash_write`。每次启动仅在 pflash 首次成功写入 15 字节键名
`kv_blob_running` 后延迟 40000 ms，此时值和最终状态尚未写入。分别在此期间发起各类复位。
按串口 QBoot 启动标记分段检查，每轮都满足键名写入、复位请求、恢复写值、提交成功、
下一次启动的顺序。下表数值为每次启动的 RT-Thread tick（1 ms）。未见新的 CRC32 错误。

| 入口 | 键名写入 | 请求 | 恢复写值 | 提交成功 | 重启前后计数 |
| --- | ---: | ---: | ---: | ---: | --- |
| TFTP /download/sync92.rbl | 18057 | 34108 | 58061 | 58066 | 439 → 440 |
| FinSH reboot | 18062 | 19908 | 58066 | 58071 | 444 → 445 |
| input btn long | 18063 | 19976 | 58067 | 58072 | 445 → 446 |
| FC06 0x0310=1 | 18066 | 20073 | 58070 | 58075 | 446 → 447 |
| FC06 0x0311=1 | 18065 | 20135 | 58069 | 58074 | 447 → 448 |

- `tftp_overlap.log`、`record.log`：复位请求等待约 24 秒，升级确认 generation 172。
  用 `fal probe paras`、`fal read 1047422 63` 读回被延迟的记录。值为 rt=18705、ft=18683、
  reboot=440，复算 CRC32 与存储值均为 0x485A8117。读回时该记录已被下一次启动更新替代。
- `button.log`：现场人员长按 BTN1 后计数升到 441，复位前日志被截断。
  首次 factory 上传超时，设备丢弃 68608 字节的不完整文件，重传校验成功。普通重启和恢复出厂
  返回 0603100001 和 0603110001，计数 442、443，恢复确认 generation 175。
- `overlaps.log`：后四项的按键路径使用串口注入相同事件，见 btn:LONG 和 System reset by button。
  最后一项从已更新的 factory 恢复非诊断应用，确认 generation 178。
- `minute.log`：非诊断 GCC 版本在进入 idle 约 49 秒后开始上传，期间出现一次 63 字节
  分配不足并触发实际 GC。升级后计数 449 → 450，rt 18710 → 18711，ft 18688 → 18689。
  传输耗时改变了复位时点，精确重叠由上述诊断实验验证。
- `keilflash.log`、`keilrestore.log`：Keil 应用 VerifyBin 成功，FinSH reboot 后计数 451 → 452。
  FC06 恢复出厂后切回 GCC 应用，reboot=453，generation 183 确认。`final_verify.log` 中两个
  VerifyBin 均通过，FC03 九项为 (65,300,80,120,0,0,0,1,8)。故障字 0x8003 与台架基线一致。
  旧设置仍报初始化不完整，后续正常加载正式配置。

### 本地回归范围

- `python tools/dev.py app`、`python tools/dev.py app-keil` 构建及 `tools/attach.py pair`
  均通过。GCC PVD 向量 0x0802CA31。Keil 应用 0 错误、0 警告。构建日志见
  `build/ide-logs/app-keil-20261224-140620-805131-61d7b0454cbc.log` 和
  `build/ide-logs/app-gcc-20261224-140554-580859-6b2114525cb6.log`。
- `python -W error tests/firmware-reliability/run.py` 覆盖写入中复位、更新快照、重复请求合并、
  锁忙、TFTP 忙、瞬时失败重试和持续失败告警。MinGW 下 FlashDB 有 9 条指针宽度转换警告，
  见 `reliability-final.log`，保留上游实现。USB 主机、Modbus 服务端、开发任务、守卫及发布资源
  测试通过，Windows 跳过两项 Linux 符号链接用例。后文列出的 8 组 CTest 复跑 23/23 通过。
- 持续写失败时，重试后仍可能丢失最后增量。加入 5 秒上限前，持续占用存储会延后复位；
  最终实现由独立硬件定时器保证上限，见下文复测。硬件复位、掉电、低压和看门狗不走
  同步流程，未将这些场景计为受控复位。

### 5 秒上限最终实板复测（实现提交 `1670d0b`）

实现提交 `1670d0b476c81a9b0b50e1c07b10e59ee816bf4e`（base
`f0f08b082eb9e11c5806543033ea478987d5ff26`）。本轮从该提交重新构建并烧录：

| 最终产物 | 字节 | SHA-256 |
| --- | ---: | --- |
| GCC 应用 `final-5s-gcc/application.bin` | 358440 | `1fb87ad553389750dd879fd5f3be1258ca82603ec1c4043b814b746ac5c7d507` |
| GCC Bootloader `final-5s-gcc/bootloader.bin` | 127536 | `05f2a0fd1ad92be118c892c82283fe01e26cf712adb820d628bb56d9feb5a38c` |
| OTA 包 `final-5s-gcc/final-5s.rbl` | 296175 | `d0c5294079fe78fe041f8b5ad61848989841f49030f1c5f271bdbd554b0ba1d9` |
| Keil 应用 `build/keil/Obj/rtthread.bin` | 357848 | `e44b8daae26011cd6828508ef933bdeaf85df02c636354331772e33f74e5762c` |
| 临时超时诊断应用 `diag5s.bin` | 358592 | `227ddcdf24ce4aa134852d1282f714d9759e4a4df6c5ca0b2e7f2bda2bfbd894` |

GCC 应用 PVD 向量核对为 `0x0802CB1D`，与 `PVD_IRQHandler` 匹配；两个 `attach.py pair`
均 `artifacts OK`。RBL 参数为 `raw=358440 pkg=296079 pkg_crc=0x08E9B56D`。Keil 应用
AC6 构建 `0 Error(s), 0 Warning(s)`，实板烧录后 FinSH `reboot` 启动到 `reboot=471`、
`production configuration loaded`，再恢复 GCC 双镜像并校验成功。

干净最终 GCC 镜像的普通路径：J-Link 双 `VerifyBin` 成功，首次启动 `reboot=454`；
Modbus `0x0310=1` 重启 `reboot=455`；Modbus `0x0311=1` 恢复出厂（generation 184）排队
`raw=358440 pkg=296079 crc=0x08E9B56D`，确认 `generation 186`；TFTP `/download/final-5s.rbl`
进入 trial 1/3（`crc=0x08E9B56D`），释放后确认 `generation 188`；FinSH `reboot` 启动
`reboot=458`；串口 `input btn long` 走 `btn:LONG` / `System reset by button` 启动
`reboot=459`。各次均 `production configuration loaded`，无 CRC32 或强制超时告警。

#### 5 秒定时器实测（临时 diag5s 构建）

诊断补丁在 `fdb_write_kv_blob()` 持有 `production_db_lock` 后对首次
`kv_blob_running` 写入延迟 20000 ms 并打印 `REBOOT5S block begin`，该临时补丁已还原。
第一次请求启动 5 秒一次性硬定时器；超时回调写 RTC 备份寄存器 `BKP19R` 标记后复位，
下一次 `db_paras_init` 清除标记并输出
`forced reboot: storage sync deadline expired or timer unavailable`。
两轮实测所有入口都在约 5 秒复位、没有出现 `REBOOT5S block end`，未等待 20 秒存储延迟：

| 入口 | 请求到 QBoot 启动耗时 | 结果 |
| --- | ---: | --- |
| FinSH `reboot` | 5.119 s | 超时告警后正常启动 |
| Modbus `0x0310=1` 重启 | 5.090 s | 超时告警后正常启动 |
| `input btn long`（按键事件） | 5.115 s | 超时告警后正常启动 |
| Modbus `0x0311=1` 恢复出厂 | 5.096 s | Bootloader 恢复最新 factory，`Release firmware success`；下一次启动告警并加载配置 |
| TFTP `/download/final-5s.rbl` 升级 | 5.008 s | QBoot 释放最新镜像（trial 1/3），下一次启动告警并 `application confirmed (generation 193)` |

日志：`diag5s_timeout_round1.log`、`diag5s_timeout_round2.log`、
`diag5s_timing_round1.txt`、`diag5s_timing_round2.txt`。工厂恢复及 TFTP 超时后 board
均恢复到 GCC 最新干净镜像；最终 `VerifyBin` 应用/Bootloader 双成功，FC03 九项配置为
`(65,300,80,120,0,0,0,1,8)`，故障字 `0x8003`。

#### Keil 20 秒阻塞与 5 秒上限复测（2026-12-24）

为补齐“5 秒阻塞注入只在 GCC 验证”的缺口，在提交 `6d8ef3e` 上临时加入与 GCC 相同的
`kv_blob_running` 首次写延迟 20 秒补丁，使用 Keil AC6 重建诊断应用：
`diag5s-keil.bin`，357992 B，SHA-256
`d10f252a9f5aaf5ac4dd0ba91b7d079955acc85df7b7ed132513d5d38b3809d9`；构建
`0 Error(s), 0 Warning(s)`。串口、J-Link 和配置均恢复到干净镜像，临时补丁已移除。
实测请求到 QBoot 启动的耗时如下：

| 入口 | Keil 请求到 QBoot 启动耗时 |
| --- | ---: |
| FinSH `reboot` | 5.093 s |
| Modbus `0x0310=1` 重启 | 5.116 s |
| `input btn long`（按键事件） | 5.107 s |
| Modbus `0x0311=1` 恢复出厂 | 5.097 s |
| TFTP `/download/final-5s.rbl` 升级 | 4.991 s |

五条路径的下一次启动均输出
`forced reboot: storage sync deadline expired or timer unavailable`；两轮日志中
`REBOOT5S block begin` 共 5 次、`REBOOT5S block end` 0 次，说明 Keil 镜像也由
独立 5 秒硬件定时器复位，未等待 20 秒存储阻塞。日志位于
`build/board-issues/final-5s-keil/diag5s-keil-round1.log`、
`diag5s-keil-round2.log` 与计时文件 `diag5s-keil-timing-round*.txt`。
恢复源码后重建的 Keil 应用为 357848 B，代码/RW/ZI 大小与干净基线一致，仅 4 字节
编译时间戳不同（SHA-256
`c4fe00020750b26017ab1d523a36a9d0487ecd68c3e075d8e190ce2ddbeab226`），构建
`0 Error(s), 0 Warning(s)`；板卡最终恢复干净 GCC 镜像。

#### SPI NOR 页编程与擦除瞬间真实掉电（2026-12-24）

使用 W25Q01 上经确认全为 `FF` 的空闲尾部：`download` 相对地址
`0xD4000..0x100000`（176 KiB）和 `factory` 相对地址 `0x80000..0x100000`
（512 KiB）。不触碰 `paras`、`boot_state` 槽、有效应用/OTA 镜像头或 factory 有效镜像。
诊断命令和镜像只在本地临时构建（页编程诊断命令使用 16 B 逐字节写入；
擦除诊断在每个 4 KiB 间隔写入一页后整段擦除 512 KiB）。日志位于
`build/board-issues/final-5s-keil/`，诊断源码已全部移除。

- **页编程中断**（`spi-prog-cut4.log`）：现场人员切断控制板主电源并等待 5 秒恢复。
  串口记录停在 `SPI_PROG PASS=0 value=0xFE begin`，未出现该轮 `end`。恢复后
  `spi_inspect` 读到 `download` 704 页首 16 B 均 `FE`；`factory` 有 1771 页为 `FE`、
  276 页仍为 `FF`，并在 `0xEEB00` 捕获唯一部分页：
  `FEFEFEFEFEFEFEFEFEFEFEFEFEFFFFFF`（前 14 字节已编程、后 2 字节未编程）。
  这直接证明掉电命中了单字节/页编程过程，而非仅发生在写入块之间。重启后应用正常启动，
  `production configuration loaded`，没有 CRC32 或强制复位告警。
- **擦除中断**（`spi-erase-cut4.log`）：在 512 KiB 的 8 个连续 64 KiB 擦除命令执行到
  `cycle=15 erase begin tick=76434` 时断电，未出现该周期 `end`。恢复后
  `spi_erase_inspect` 记录 `non_ff=57105 pages=224 first=0xE0000 last=0xFF0FF`；
  `spi_inspect` 记录 19 页仍为写入图案 `AA`、204 页为 `00`、1824 页为 `FF`，并有
  1 页混合损坏数据 `FF49E350F53626FE0133FB4B89D9F1BB`。这证明擦除序列中断后留下
  “已擦除/未擦除/异常中间态”并存的扇区；这些区域随后由 `spi_clean` 完整擦除为 `FF`
  并校验通过。
- 断电测试完成后清理两段测试区并确认 `non_ff=0`；重新完整构建干净 GCC 应用
  358440 B（SHA-256
  `58d63480a337b0e5b6a8b4265a331cd39ae03d300ebca078bb3e76933dc8b534`，与已验证
  `1fb87ad...` 仅有 5 字节编译时间戳差异）及 Bootloader 127536 B
  （`05f2a0fd1ad92be118c892c82283fe01e26cf712adb820d628bb56d9feb5a38c`），J-Link
  双 `VerifyBin` 成功；干净启动 `reboot=494`、`production configuration loaded`，
  无 CRC32/强制超时告警，FC03 读回 `(65,300,80,120,0,0,0,1,8)`。工作区无未提交源码改动。

#### 最新提交的既有 issue 回归

- **#64 自动回滚**（`rollback.log`）：上传 `diag-bad.rbl`（trial 1/3，
  `crc=0xEFE1E4E0`），连续 `usage fault` 后进入 trial 2/3、3/3，
  `rolling back to factory`，`rollback image queued: raw=358440 pkg=296079 crc=0x08E9B56D`，
  `Release firmware success from download to app.`，启动 `reboot=463`；无 CRC32 错误。
- **#78 配置损坏与恢复**（`diag78.log`、`after78_boot.log`、`after78_fc16_reset.log`）：
  `diag-78.rbl` 确认 generation 200；执行 `corrupt78` 输出
  `del cfg_v1_0: 0 | del cfg_v1_1: 0 | set setting: 0`。恢复最新干净应用后 FC03 返回
  `83 04`；FC16 写回 `(65,300,80,120,0,0,0,1,8)` 应答 `1001100009`，读回一致；复位后
  `reboot=466`、`production configuration loaded`，FC03 读回一致。
- **#82 写入失败重试**（`diag82_boot1.log`、`diag82_boot2.log`）：
  `diag-82.rbl` 首次启动 `reboot=467`，输出 `INJECT82: fail first running write` 和
  `wr kv_blob_running failed: 3`；下一次启动读出 `reboot=468`；恢复最新干净固件后
  `reboot=469`，证明失败后重试已持久化。
- **#83 畸形 CAN 帧**（`can83.log`）：USBCAN-2E-U 注入后，最新固件串口输出
  `W/detector: CAN1 RX reject len=6 ide=1 ...`、`W/detector: CAN2 RX reject len=6 ...`、
  `W/bms: CAN2 RX reject len=7 ...`。

#### 本轮离线回归与 CI

- 8 组 CTest 23/23 通过：config-shadow 6/6（最终复跑 `widetemp_config_restart_full` 330.19 s），
  tftp-policy 1/1、firmware-core 1/1、desktop 7/7、tftp-download 2/2、maintenance-ui 3/3、
  mainwindow-settings 1/1、history 2/2。Python 主机/工具回归和后端中断回归全部通过；
  Windows 上 2 项 Linux 符号链接用例按条件跳过。
- 实现提交 `1670d0b` 的 CI run `51532810385`：4/4 jobs 通过（Windows desktop、Firmware
  application、Firmware bootloader、Verify release artifacts）。四份日志 checkout 的
  PR merge ref 为 `4e342cf63d49e2ec06647453dd42b85e06c2bb20`；GitHub compare 与 head
  文件差异 0。应用任务 8 条警告均为 FlashDB 上游 `fdb_file.c`；发布验证 1 条 Node
  Buffer 弃用警告；Bootloader 0 警告。完整日志保存在本地 `build/board-issues/ci-51532810385-*.log`。

## 修复前的基线记录（3ffa0cd）

2026-12-24，STM32F407ZE 控制板，RT-Thread 5.1.0。测试使用 J-Link（SWD 4000 kHz）、
COM5（115200 8N1）、维护口 `192.168.123.100:502`（PC `192.168.123.11/24`）和
USBCAN-2E-U 通道 1；执行器与真实灭火输出已隔离。验证对象为当前分支
`fix/open-issues-83-82-78-64` 的 `3ffa0cd` GCC 构建。故障注入使用单独的诊断镜像，
除本验证文档外，工作区后续仅补充主机测试文件。未修改 RT-Thread、FlashDB、QBoot
等第三方源码。

**范围说明**：按用户最终决定，本次不处理 P1-2（旧 Bootloader 兼容/版本门控）、P1-3
（旧应用/旧 factory 确认标记与循环保护）、P3-7（共享代码重构与导出清理）；其余
P1-1、P2-1~P2-5、P3-1~P3-6、P3-8 及残余风险中可低风险处理项（factory 长度前置校验、
应用确认写重试、单槽失败回退/日志）已实现并验证。上列三项按用户决定不处理，不计为
未解决项。

**复审状态**：四项 issue 的关键路径已使用上述构建和诊断镜像进行实板复测。
运行统计 CRC 告警对应一条无效记录，详见 #82。P2-1 新 download 保护、P2-3/P2-2 raw CRC 拒绝、
P2-4 持久化失败 fail-closed、P3-6 瞬时 I/O 失败保留请求等失败路径也已逐项实板验证。
原始串口日志、输出和诊断镜像保存在本地 `build/board-issues/`，未纳入仓库。

## 版本与产物

| 项 | 值 / SHA-256 |
| --- | --- |
| 验证提交 | `3ffa0cd`（`fix/open-issues-83-82-78-64`） |
| GCC 应用 `final-head-gcc/application.bin` | 357632 B，`04e00981a9a1c163b26c02575e8e311457a0982ed4a550e0dca2442dd318615c` |
| GCC Bootloader `final-head-gcc/bootloader.bin` | 127536 B，`05f2a0fd1ad92be118c892c82283fe01e26cf712adb820d628bb56d9feb5a38c` |
| 应用 RBL `final-head.rbl` | 295289 B，`5d1c6233d0b6ec96280d34a9c98c5e737629688c41c83adccdf6721f8fe7b8ac`，`pkg_crc=0x0BA335E2`，`raw=357632`，`pkg=295193`，raw CRC `0x00C4433A` |
| P2-1 未确认注入 `diag-noconfirm.rbl` | 295290 B，`0a0267ee95be4b437f3d69d1d9a43880f9bca5f4b514d5ccd30e31ab7487a44f`，`pkg_crc=0x1FBC2E3E` |
| raw CRC 错误注入 `badraw.rbl` | 295289 B，`3ecd4265d6e3ac88e9890a81d89d4833682e93d82353f11aa40bc7e4bf3fed29`（RBL 头与封装 CRC 合法，解压后 raw CRC 错误） |
| 崩溃回滚注入 `diag-bad.rbl` | 274534 B，`9830bbbd42610f9f14837daac8dd9445ca9814e0d1baa88636c017a38b2b7cd7`，`pkg_crc=0xEFE1E4E0`，`main()` 执行 `udf #0` |
| #82 写入失败注入 `diag-82.rbl` | 295517 B，`6b1b5c761ca5ebac3c9d98d8466e9b65efccde6fc618d9d3d1f8cae248b06091` |
| #78 配置破坏诊断 `diag-78.rbl` | 295565 B，`a081473d99e509ae54c2db53aac1aa3d98f070d89ce386bd847ec0b924f43aa7` |

诊断 RBL 与临时诊断 Bootloader（`diag-boot-persist-note.bin` 127544 B、
`diag-boot-persist-count.bin` 127552 B、`diag-boot-restore-io.bin` 127608 B）
均为当前源码的本地临时未提交补丁，仅用于故障注入，不进入仓库。

GCC 10.3.1 编译日志（`s1_app_build.log`、`s1_boot_build.log`）：应用 ROM
`354112 B / 393120 B`（90.08%），RAM `84736 B / 128 KB`；Bootloader ROM
`125340 B / 131072 B`（95.63%），RAM `41396 B / 128 KB`。J-Link `VerifyBin`
应用 `0x08020000`、Bootloader `0x08000000` 均 `Verify successful.`
（`head_00_flash_app.log`、`head_00_flash_boot.log`）。最终板内读回
`final_board_app.bin` / `final_board_boot.bin` 与上述干净产物 SHA-256 完全一致
（`final_board_readback.log`）。固件源码与 `690f8da` 一致（`690f8da..3ffa0cd`
仅改 Qt 测试与文档），此前 Keil MDK5 应用（AC6）/ Bootloader（AC5）Rebuild
均 `0 Error(s)`。本轮另用当前提交重建并实测 Keil 双镜像，结果见下文。

## #64 升级自确认、自动回滚与恢复出厂

1. **OTA 自确认**（`head_03_ota_confirm.log`）：经 TFTP 上传 `final-head.rbl`
   到 `/download/`，Bootloader 记录
   `pending firmware detected; trial 1/3 (crc=0x0BA335E2)` 和
   `Release firmware success from download to app.`；运行后在 `12-24 10:57:23`
   记录 `application confirmed (generation 121)`。
2. **P2-1 3/3 时上传不同合法 download 镜像**：使用 `diag-noconfirm.rbl` 连续复位，
   依次进入 trial 1/3（`resume_02_p21_trial1.log`）、2/3
   （`resume_03_p21_trial2.log`）、3/3（`resume_04_p21_trial3.log`）。3/3 后上传
   不同于失败镜像的合法 `final-head.rbl`，`resume_05_p21_newimage.log` 记录：

   ```
   unconfirmed firmware reached 3/3 trials; rolling back to factory
   new valid download image differs from failed trial; skipping factory rollback
   pending firmware detected; trial 1/3 (crc=0x0BA335E2)
   Release firmware success from download to app.
   application confirmed (generation 136)
   ```

3. **3/3 自动回滚**（`resume_16_rollback.log`）：上传 `diag-bad.rbl`
   （`pkg_crc=0xEFE1E4E0`）到 `/download/`，每次启动在 `main()` 执行 `udf #0`
   触发 usage fault 后看门狗复位；第 3 次后自动从 factory 恢复并确认：

   ```
   pending firmware detected; trial 1/3 (crc=0xEFE1E4E0)
   usage fault:
   boot trial 2/3; waiting for application confirmation
   usage fault:
   boot trial 3/3; waiting for application confirmation
   usage fault:
   unconfirmed firmware reached 3/3 trials; rolling back to factory
   rollback image queued: raw=357632 pkg=295193 crc=0x0BA335E2
   Release firmware success from download to app.
   application confirmed (generation 149)
   ```

4. **P2-4 状态持久化失败 fail-closed**：
   - `diag-boot-persist-note.bin` 在持久化待确认 trial 时让两个槽写入失败
     （`head_07_persist_note.log`、`head_08_check.log`）：日志包含
     `boot state slot 1 write failed`、`falling back to slot 0`、
     `boot state slot 0 write failed`、`cannot persist pending firmware trial`、
     `Cannot persist pending firmware trial; blocking firmware release`，未释放待确认固件。
   - `diag-boot-persist-count.bin` 在持久化 trial 计数时让两个槽写入失败
     （`head_09_persist_count.log`）：日志包含
     `cannot persist boot trial counter; failing closed`、
     `Boot state preparation failed closed; blocking firmware release`，未释放待确认固件。
5. **单槽失败回退与应用确认写重试**：
   - `head_05b_slotfail.log`：`boot state slot 1 write failed` 两次后
     `boot state primary slot 1 failed; falling back to slot 0`，随后
     `application confirmed (generation 125)`。
   - `head_06_confirmretry.log`：两个槽均写入失败，日志
     `application confirmation write failed`、`application confirmation attempt 1/3 failed`，
     约 5 秒后重试成功，记录 `application confirmed (generation 127)`。
6. **P3-6 恢复出厂瞬时 I/O 失败保留请求**：临时刷入
   `diag-boot-restore-io.bin`（`resume_07_diagboot_boot.log`），通过 Modbus 发起恢复出厂
   （generation 137）。首次启动日志（`resume_08_p36_firstboot.log`）：

   ```
   factory restore requested (generation 137)
   factory restore: download write failed at 0
   factory restore: I/O failure; request retained for next boot
   Boot state preparation failed closed; blocking firmware release
   boot confirmation skipped: factory restore pending
   ```

   下一次启动（`resume_09_p36_retry.log`）保留并执行同一请求：

   ```
   factory restore requested (generation 137)
   factory image queued: raw=357632 pkg=295193 crc=0x0BA335E2
   Factory restore image queued; skipping USB OTA scan
   Release firmware success from download to app.
   application confirmed (generation 139)
   ```

   随后恢复干净 Bootloader（`resume_10_cleanboot.log`）。
7. **P2-3 factory 镜像 raw CRC 错误拒绝**：上传 `badraw.rbl` 到 `/factory/`
   （`resume_11_badraw_factory_upload.log`），TFTP 按 RBL 头与封装 CRC 接受；Modbus
   发起恢复出厂（generation 140）后，`resume_12_p23_badraw_factory.log` 记录
   `image check: raw CRC mismatch`、
   `factory restore: invalid factory image (decompressed raw CRC-32 mismatch)`、
   `factory restore: invalid factory image; clearing request and booting current app`；
   未释放待确认固件并启动当前应用。随后重新上传合法 `final-head.rbl` 到 `/factory/`
   （`resume_14_factory_good_again.log`）。
8. **P2-2 download 镜像 raw CRC 错误不武装 trial**：上传 `badraw.rbl` 到
   `/download/`（`resume_13_p22_badraw_download.log`），Bootloader 日志：

   ```
   download image invalid (decompressed raw CRC-32 mismatch); not arming trial
   Qboot app crc check fail. cal.crc: 00C4433A != raw.crc: 00C4433B
   Qboot firmware check fail. partition "download" app check fail.
   Jump to application running ...
   ```

9. **Modbus 合法恢复出厂路径**（`resume_15_modbus_factory_clean.log`）：FC06
   `0x0311=1` 发起恢复出厂（generation 142），Bootloader 记录
   `factory image queued: raw=357632 pkg=295193 crc=0x0BA335E2`、
   `Factory restore image queued; skipping USB OTA scan`、
   `Release firmware success from download to app.`，运行后确认
   `application confirmed (generation 144)`。
10. **Qt 上位机恢复出厂与目标地址**（`resume_31_qt_factory_output.txt`、
    `resume_32_qt_factory.log`）：

    ```
    initial_connect_enabled=1 factory_enabled=0
    factory_enabled after 1100 ms
    dialog_present=1 target_in_dialog=1 ok_button=恢复出厂固件 default_is_cancel=1
    accepted_status=设备已接受恢复出厂固件请求，重启后由 Bootloader 恢复出厂固件；请重新连接确认 factory_enabled=0
    ```

    板端日志确认 generation 158 请求、最终镜像排队并释放，运行后
    `application confirmed (generation 160)`。测试后板内读回的应用与 Bootloader
    均与当前 HEAD 的干净 GCC 产物一致。

## #78 旧设置不可信 + 无正式配置时的恢复（含 P3-8 静态 shell 优先级）

使用 `diag-78.rbl` 执行 `corrupt78` 删除 `cfg_v1_0/1` 并写入全 FF 旧设置
（`resume_20_diag78_boot.log`、`resume_21_corrupt78_output.txt`：
`corrupt78 del cfg_v1_0: 0 | corrupt78 del cfg_v1_1: 0 | corrupt78 set setting: 0`）。
随后启动日志含 `parameter initialization incomplete`、
`legacy setting invalid; write full maintenance config`
（`resume_22_diag78_after_corrupt.log`）。

- **维护口 FC16 恢复**（`resume_23_fc16_recovery.txt`、`resume_24_after_fc16_reset.log`）：
  写入完整九项 `(65,300,80,120,0,0,0,1,8)`，FC16 应答 `1001100009`，FC03 读回一致；
  复位后日志含 `reset to default`、`production configuration loaded`，FC03 保持
  `(65,300,80,120,0,0,0,1,8)`。
- **串口单字段恢复与长 FlashDB GC**（`resume_25_recorrupt.txt`、
  `resume_26_recorrupt_boot.log`、`resume_27_shell_set9.txt`、
  `resume_28_shell_set8.txt`、`resume_29_shell_reset.log`）：再次破坏配置后，
  `paras set bright 9` 返回 `Configuration saved; live update posted.` 且
  `bright->9%`；`paras set bright 8` 同样保存成功并 `bright->8%`，FC03 读回与控制值
  一致。复位后日志含 `production configuration loaded`，FC03 读回亮度 8。
- `lince_FireExitingGuisherController/rtconfig.h` 静态配置
  `FINSH_THREAD_PRIORITY=25`，`paras_shell.c` 不再运行时修改 `current_priority`；
  长 GC 与复位期间串口未出现 `qf_port:510` 或断言输出。测试后已恢复干净应用镜像
  （`resume_30_restore_clean_after78.log`，generation 157）。

## #82 pflash 运行统计写入失败重试

使用 `diag-82.rbl` 让每次启动的首次 `kv_blob_running` 写入返回 `FDB_WRITE_ERR`：

- 首次启动 `resume_17_diag82.log`：`reboot=419`，
  `INJECT82: fail first running write`，`wr kv_blob_running failed: 3`。
- 再次复位 `resume_18_diag82_after.log`：记录 `reboot=420`，首次写再次注入失败。
  计数连续递增支持重试有效，日志未直接记录重试成功时间。
- 恢复干净应用 `resume_19_restore_clean_after82.log`：经 TFTP 上传
  `final-head.rbl`，trial 1/3 并释放，运行后读出 `reboot=421`，最终
  `application confirmed (generation 153)`，证明两次注入失败后的重试均已持久化。

主机回归另覆盖 dirty 保持、并发序列、锁忙、未初始化数据库（`init_ok == false`）及
读取失败分支。

### 运行统计 CRC 告警

`resume_30_restore_clean_after78.log`、`resume_32_qt_factory.log` 和两次真实断电后的日志
均有 `kv_blob_running@0x00000D7C` CRC32 错误。首次出现早于本轮断电。
COM5 只读执行 `fal probe paras`、`fal read 0xd7c 63`（`pr92_fal_running.log`），
读得状态字节 0x07。按 FDB_WRITE_GRAN=1 和 FlashDB 的状态表解码为 `FDB_KV_ERR_HDR`。
该项 24 字节值区全 FF，按 FlashDB 布局复算 CRC32 为 0x285EF321，存储值为 0x791FA443。
FlashDB 扫描时会报告该错误，有效键查找要求 CRC 正确且状态为 FDB_KV_WRITE。
**定位结果**：新记录的键名已写入，值区尚未写入，恢复扫描将未提交的 PRE_WRITE
标成 ERR_HDR。现有证据最符合 TFTP 升级自动复位打断分钟统计写入。

1. `resume_29_shell_reset.log` 11:53:50 加载 reboot=426、rt=18589、ft=18567。
   应用启动将 reboot 加至 427，11:53:51 进入故障状态。首个分钟周期的预期值为
   rt=18590、ft=18568、reboot=427。按 STM32 小端布局及 4 字节零填充计算，
   该组数据的 FlashDB CRC32 恰为记录头的 0x791FA443。
2. `resume_30_restore_clean_after78.log` 11:54:50 提示 1 秒后自动复位。
   11:55:07 FlashDB 报告旧键更新失败并尝试恢复，随后报告 0xD7C CRC 错误。
   11:55:08 加载 reboot=427、rt=18589、ft=18567。本次更新的运行、故障时间
   各 1 分钟没有持久化，启动计数保留。该事件发生在后续手动断电实验之前。
3. 本地 `widetemp_config_restart` 使用仓库 FlashDB 文件后端，先提交上一组值，
   再在新键名写完后强制退出进程。重开前状态字节为 0x7F，恢复后为 0x07。
   连续两次重新打开数据库均读回旧值，故障记录 63 字节与实板一致。

基线已有 TFTP 延时后直接复位和分钟统计任务。复位时在途写入无法返回给原线程，
因此 #82 的写失败重试无法覆盖此窗口。串口没有 SPI 写事务级时间戳，不能唯一
排除值写入前发生 I/O 错误。受控复位同步的修复与验证见本文首节。
未手工擦除参数区。生产配置加载成功与旧设置校验失败分别记录。

## #83 畸形 CAN 帧发布固件日志

USBCAN-2E-U 通道 1 以 250 kbps 注入探测器 6 字节帧与 BMS 7 字节帧
（`head_04_can83.log`）：

```
12-24 10:59:22 W/detector: CAN2 RX reject len=6 ide=1 rtr=0 type=0 length=1
12-24 10:59:22 W/detector: CAN1 RX reject len=6 ide=1 rtr=0 type=0 length=1
12-24 10:59:22 W/bms: CAN2 RX reject len=7 ide=1 rtr=0 type=0 length=1
```

BMS 仅 CAN2 注册过滤器、探测器 CAN1/CAN2 冗余；计数器饱和不再回绕由主机回归覆盖。

## 实际断电恢复（隔离台架，2026-12-24）

两次均由现场人员断开并恢复主电源。原始记录见 `pr92_power_cycle.log`。

- 正常运行断电通过。现场确认电源灯熄灭，上电后 QBoot 正常启动，
  `reboot=429`，FC03 运行时间从 2173 s 回到 57 s，九项生产配置与断电前一致。
- QBoot 写入中途断电通过。FC06 返回 `06 03 11 00 01`，恢复请求 generation 161。
  在本次 Bootloader 的 `qboot.c:754`（`0x08007f14`）设置硬件断点，忽略前 12 次命中。
  串口最后显示 14%，断点处 R7 为 57344，R1 为 16（下一次待打印的百分比）。
  `pr92_partial.bin` 前 57344 B 与应用镜像一致，其余 300288 B 全为 0xFF，
  SHA-256 为 `8219be4dd56a94d049003772477615a7f8c4e44f8fdc4e27ff216b2489d2302b`。
  上电后 `same pending firmware already in trial 2/3`，随后 `Release firmware success from download to app.`，
  `reboot=430`，`application confirmed (generation 164)`，FC03 九项读回一致。未重新烧录。
  本次断电点在写入块之间，未覆盖 Flash 正在编程单个字时掉电。

断电前 GDB 会话退出时报 `Could not start CPU core`。重新连接 J-Link 后，
`pr92_verified_after_power.log` 记录两项 VerifyBin 均成功，维护口读取运行时间 210 s。

### Bootloader 异常注入

在隔离台架用 J-Link 于 `boot_state_prepare_boot` 入口 0x08001ff8 暂停，移除硬件断点，
单次将 PC 指向同一镜像中的 `udf #255`，未改写 Flash。串口 `pr92_bootfault.log` 记录
`pc: 0x08000a96`、`hard fault on thread: Qboot`、`UNDEFINSTR`，随后再次出现
`Qboot startup`、`Jump to application running` 和 `reboot=431`。单次异常后自动恢复通过。
未验证永久损坏的 Bootloader，应用回滚机制无法修复自身无法运行的 Bootloader。

## 维护口超时与重连

- 实板 TCP 接收超时通过。FC03 读取 `0x0110` 起的九个寄存器，在第 4 字节后暂停。
  等待 2.8 s、2.9 s 后发送剩余字节均收到完整应答。另两次仅发前 4 字节，
  对端分别在 3.00051 s、3.00013 s 关闭连接。四次重连均读回 `(65,300,80,120,0,0,0,1,8)`。
  此项只验证接收超时，不覆盖写配置耗时或 Qt 读超时。
- Qt 回环通过。本地 `tests/modbus/config_widget_test.cpp` 让模拟设备保存后延迟 70 秒应答。
  写入等待超时后界面提示“写入结果未知”，禁用写入和恢复，重新读取后恢复操作，无重复写入。
  同时模拟读请求无应答，验证 3 秒超时后禁用写入，重新读取成功才恢复。
  `ctest --test-dir build/pr92-final-modbus -R ^modbus_config_widget$` 用时 85.26 s。

### FlashDB 长时间 GC 与容量边界

临时应用 `pr92-gc2.bin` SHA-256 为 `c7791501167a2982b459b7f38e81a9c73b06650f024dc33346b4817b7b8b4b3e`。
通过串口诊断命令在持有生产数据库锁时重复覆盖独立测试键 `pr92_gc_tmp`。
设备报告扇区 4096 B，容量 1 MiB。首次尝试的 3968 B 值加头部、键名和 88 B 预留空间后无法分配。
改用 3900 B 值触发实际 GC。在项目的状态写包装函数识别到扇区进入 FDB_SECTOR_DIRTY_GC
时注入一次 65000 ms 延迟，无第三方源码修改。

- `pr92_gc2.log`、`pr92_gc2_more.log` 中 tick 从 1239434 到 1304437，延迟 65.003 s。
  `pr92_gc_monitor.log` 记录 FC03 配置读取返回 83 06，运行时间仍递增。期间未见复位或断言。
- **容量边界**：第 253 号写入回收后仍无法分配 3935 B，返回 FDB_SAVED_FULL（7）。
  长时占锁与释放后恢复通过，超大记录重试未成功。测试键删除返回 0，九项配置再次可读。
  GC 改变了空闲空间分布，未格式化参数分区。随后多次启动未再看到上述 0xD7C CRC 报错。
- **3935 B 是否可能出现及后果评估**：`3935 B` 是测试键 `pr92_gc_tmp`（11 B）+ 值
  3900 B + 固定 KV 头 24 B 的总节点大小，不是生产键尺寸。生产记录最大为
  `kv_blob_record` 70 B，运行统计 `kv_blob_running` 63 B，正式双槽配置各 60 B，
  兼容旧配置各 66 B；全部活跃生产键合计约 508 B，远小于单扇区 4080 B 可用空间，
  当前所有写入入口均为固定结构，没有任意长度 blob 或外部输入路径，因此该极限工况
  不会由现有固件产生。人为持续覆盖 3935 B 记录会在仅剩一个 GC 保留空扇区时占满空间，
  `set_kv()` 在删除旧值前即返回 `FDB_SAVED_FULL(7)`，旧有效值保留；配置适配层
  fail-closed 返回错误，运行统计保持 dirty 并按现有策略重试，受控复位仍受 5 秒上限
  约束，最多丢失最后一次增量。若未来新增数 KB 级记录并与其它活跃记录混用，还可能在
  GC 搬移失败后仍格式化源扇区而丢失该大记录；因此未来引入大 blob 前需要显式尺寸上限
  和容量测试，当前生产数据模型不受影响。
- 恢复原 GCC 应用，`pr92_gc_fc16.log` 记录亮度 9、8 两笔整组写入均应答 `1001100009`，
  耗时约 54、52 ms。复位后 `pr92_restored.log` 记录 reboot=435 和正式配置加载，九项读回一致。
  此处测量的是注入延迟后的设备行为，不推断自然 GC 必然耗时超过 60 秒。

### Keil 双目标与最终恢复

执行 `python tools/dev.py app-keil` 和 `python tools/dev.py boot-keil`，两个 AXF/BIN
均通过 `tools/attach.py pair`。以下为各工程 `build/keil/Obj/rtthread.bin`。

| 目标 | 字节 | SHA-256 | 构建结果 |
| --- | ---: | --- | --- |
| 应用 AC6 | 356968 | `7b2ee4fec3e07f5c233c0ae6a8315e60d954ad94710d367dacdf649df43f944e` | 0 错误，0 警告 |
| Bootloader AC5 | 129508 | `e71bdc76da88a48324d41c2b25f300467167287fc19d5e1661253e6e9db2fc06` | 0 错误，96 警告 |

`build/ide-logs/boot-keil-20261224-131902-695718-a07dcd3952eb.log` 含 QBoot 枚举混用 93 条、
RT-Thread condvar 符号转换 2 条、QuickLZ 未使用函数 1 条。保留上游警告，不单独阻塞启动验收。
`pr92_keil_dual.log` 两项 VerifyBin 成功，`pr92_keil_startup.log` 显示 QBoot 跳转、reboot=436、
生产配置加载，FC03 读回九项一致。恢复 GCC 后 `pr92_gcc_dual.log`、`pr92_gcc_startup.log`
记录双镜像验证和 reboot=437。

在 GCC 版本发起恢复出厂（generation 165），每次跳转应用后随机等待再由 J-Link 单次切换 PC
至 `0x080213ca` 的 UDF 指令。三次抽到的等待时间集中在 4.417、4.418、4.454 s，
均命中空闲线程。`pr92_random_inject.txt` 与 `pr92_random.log` 记录三次 UNDEFINSTR、
trial 2/3、3/3、自动回滚、reboot=438 和 generation 170 确认。
`pr92_post_rollback_verify.log` 最终 VerifyBin 两项成功，FC03 返回原始九项值。

## PR #92 CI 与离线回归

- head `3ffa0cdd2064ba958b60220f80d62b96572000a7`，base `f0f08b082eb9e11c5806543033ea478987d5ff26`。
  [PR #92 CI](https://github.com/moluxuanji-lab/widetemp/actions/runs/51491641705) 四项均通过。
  四份日志的 checkout 均为 `e380ccfcc2aa9fc659a13c901141ade1fe518878`，GitHub 比较结果与 head 差异为 0 个文件。
  应用 PVD 启用与禁用检查分别得到强符号 T 和弱符号 W。CI 不含后续本地测试改动。
- 应用任务 159128681069 的 FlashDB 主机文件后端有 8 条编译警告（忽略 write 返回值与路径截断各 4 条）。
  产物验证任务 159134439504 有 1 条 Node Buffer 弃用警告。均保留日志供跟踪，不修改第三方代码，
  这些警告不单独阻塞实板验收。板端运行统计 CRC 告警分析见 #82。

- ARM GCC 10.3.1 release：应用、Bootloader 均构建成功，产物与上表一致；应用目录
  `python ../tests/firmware-reliability/check_pvd.py` 通过
  （干净镜像 `PVD_IRQHandler T, vector 0x0802c8b5`），两个链接包装符号均存在。`tools/attach.py pair` 对应用与
  Bootloader 实际 ELF/BIN 配对均返回 `artifacts OK`。Qt/CMake 主机测试使用
  MinGW GCC/G++ 15.1.0、Qt 6.12.0、CMake 3.30.5、Ninja 1.12.1 和 libcurl 8.23.0，
  全部在独立新构建目录完成。
- Python：
  - `python -W error tests/usb-host/run.py`：Bootloader/应用 `boot_state`、真实 QuickLZ
    解压、完整 RBL 校验、FAL 故障注入、P2-1 新 download/release sign 保护、头读取失败、
    回滚 copy 失败保留 trial、状态持久化失败 fail-closed、generation 回绕、
    `boot_state_load/store(NULL)`、恢复出厂失败路径通过。
  - `python -W error tests/firmware-reliability/run.py`：`storage`、`pvd`、`paras`、
    `can`、`shell_priority_config`、`keil_project_manifest` 通过。
  - `python tests/modbus/server_counters_test.py`：诊断计数、`0x0311` 能力/维护门控/
    非法值/持久化失败/发送失败仍复位、版本块等全部通过。
  - `python -W error tools/test_dev_tasks.py -v`（20 项）、
    `python -W error tools/test_dev_guards.py -v`（17 项，2 项 Linux 专用符号链接
    用例在 Windows 按条件跳过）、
    `python -W error tools/test_release_assets.py -v`（28 项）全部通过。
- CMake/CTest（共 23 项，`ctest --output-on-failure --no-tests=error` 全部通过）：
  - `tests/modbus/config-shadow` 6/6：`widetemp_config_shadow`、
    `widetemp_config_flashdb`、`widetemp_config_flashdb_faults`、
    `widetemp_config_flashdb_commit`、`widetemp_config_restart`、
    `widetemp_config_restart_full`（1 MiB 场景最终复跑 270.08 s）。
  - `tests/tftp-policy` 1/1：`widetemp_tftp_policy`。
  - `tests/firmware-core` 1/1：`widetemp_firmware_core`。
  - `widetemp-desktop`（`WIDETEMP_BUILD_MODBUS_TESTS=ON`、
    `WIDETEMP_BUILD_RESTART_TESTS=ON`）7/7：`widetemp_network_settings`、
    `widetemp_can_monitor`、`modbus_uptime_protocol`、`modbus_uptime_widget`、
    `modbus_config_widget`、`widetemp_restart_protocol`、`widetemp_restart_button`。
  - `tests/tftp-download` 2/2：`tftp_download_test`、`tftp_widget_test`。
  - `tests/maintenance-ui` 3/3：`maintenance_ui`、`combo_style`、`desktop_ux`。
  - `tests/mainwindow-settings` 1/1：`mainwindow_settings`。
  - `tests/history` 2/2：`history_data`、`history_widget`。
- P3-7 按要求未做共享逻辑重构与导出清理；保留各模块独立实现。

## 未测项与限制

- Qt 拒绝、断连、超时通过主机回环验证。实板执行了成功恢复、TCP 分段超时及 GC 忙响应。
- 故障注入覆盖指定启动点和三次随机延时，未遍历所有启动阶段；Keil 已完成启动、配置读回
  以及 20 秒存储阻塞下五条复位入口的 5 秒上限复测，见 `final-5s-keil/`。
- 台架测试前后故障字均为 `0x8003`（有效、探测器总线开路、BMS 故障），串口有 `System fault`。
  旧设置损坏后仍保留，启动报告 `parameter initialization incomplete` 后加载正式配置。
  验收仅针对隔离台架上的 PR 功能，不作为现场系统健康或放行依据。
- 诊断 RBL 与临时诊断 Bootloader 均为本地未提交故障注入补丁；验证结束后已恢复干净
  应用和 Bootloader，最终板内读回哈希与当前 HEAD 干净产物一致。
- 页编程/擦除掉电在 W25Q01 空闲尾部通过诊断镜像真实切电验证，产生了部分编程页和
  擦除中间态；清理测试区并恢复干净应用后未复现 CRC32 或配置损坏。此验证不等价于
  对所有芯片批次、低温/低压或极短脉冲时序的穷举。
- 按用户最终决定，P1-2、P1-3、P3-7 未处理（无旧 Bootloader/旧应用/旧 factory 上线
  场景，且不进行共享代码重构），不计为未解决项。
