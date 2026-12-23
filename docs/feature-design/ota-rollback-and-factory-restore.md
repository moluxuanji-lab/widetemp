# OTA 启动自确认、自动回滚与恢复出厂固件

本功能解决两类现场问题：OTA 后应用只要能通过向量表检查但启动即崩溃时会无限重启；
以及现场没有串口时无法触发 Bootloader 从 `factory` 分区恢复应用。实现只修改项目自有
的 `applications/`、`shared/` 与配置层，不改动 QBoot、RT-Thread、FlashDB 等第三方源码。

## 版本前置条件与兼容性

自确认、自动回滚与恢复出厂需要 **应用与 Bootloader 同时升级到支持该功能的版本**：

- Bootloader 能力标识使用项目手工维护的 `lince_FireExitingGuisherController-bootloader/rtconfig.h`
  中的 `QBOOT_PRODUCT_VER`（当前 `v1.1.0 2026.12.24`），由 QBoot 既有
  `widetemp_boot_version` 只读锚点输出，应用通过 `modbus_read_boot_version()` 读取。
  不修改 QBoot 源码；该 `rtconfig.h` 为项目自有配置，不是 QBoot 包源码。
- 应用要求 Bootloader 版本不低于 `v1.1.0`（常量见 `shared/boot_state.h`）。应用在维护口
  FC03/FC06 `0x0311` 上检查该版本：低于最低版本或版本无效时返回异常 `02`，不报告恢复
  出厂能力、不写入 `FACTORY_RESTORE`，Qt 上位机按钮保持禁用。应用启动时会在串口提示
  Bootloader 版本不足。
- 旧 Bootloader + 新应用：旧 Bootloader 不读取 `system` 分区，因此 OTA 自确认/回滚与恢复
  出厂不生效；`0x0311` 被拒绝。若 `system` 中残留旧请求，新应用检测到 Bootloader 不支持
  时会将其清理为 `CONFIRMED`，避免以后单独升级 Bootloader 时意外恢复出厂。仅升级应用
  不能获得回滚保护，必须同步升级 Bootloader。
- 新 Bootloader + 旧应用/factory：旧镜像不含确认能力标记
  （`WIDETEMP_BOOT_CONFIRM_V1`，定义于 `shared/boot_state.h`），Bootloader 不会把它置为
  `TRIAL` 或计入 3 次自动回滚；直接运行或恢复到 `CONFIRMED`，不产生“每 3 次启动反复
  回滚复制”的循环。旧 factory 仍可用于显式恢复出厂，但不受自动回滚保护；需要自动回滚
  保护时，必须把 `factory` 分区更新为包含确认标记的新应用镜像。

## 启动状态存储

应用与 Bootloader 共用 `system` 分区起始的前两个 4 KB 扇区（槽 0/1），各保存一条
24 字节定长记录，布局定义在 `shared/boot_state.h`：

| 偏移 | 内容 |
| --- | --- |
| 0..3 | magic `0x57544253`（`WTBS`，小端） |
| 4..5 | 版本 1 |
| 6 | 模式：`0`=已确认，`1`=试运行，`2`=待恢复出厂 |
| 7 | 试运行启动计数（模式 1 时为 1..3） |
| 8..11 | 代次（每次写入递增） |
| 12..15 | 待确认/已确认镜像的 RBL `pkg_crc` |
| 16..19 | 待确认/已确认镜像的 RBL `time_stamp` |
| 20..23 | 前 20 字节的 IEEE CRC-32 |

槽选择、代次递增等纯逻辑集中在 `shared/boot_state.h` 的共享内联 helper。应用与
Bootloader 各自实现薄 FAL 读写适配：写入总是先擦除非当前最新槽，再写入并读回校验；
单次失败会在同一槽重试一次，仍失败时记录告警并回退覆盖当前槽（两个槽均失败则返回
失败）。最近槽损坏时回退到另一有效槽；分区为空或两条记录都无效时按“已确认”处理，
避免旧应用因升级 Bootloader 被误判回滚。

## 应用自确认

新应用镜像在 `applications/boot_state.c` 中引用常量
`BOOT_STATE_CONFIRM_MARKER`，使 `WIDETEMP_BOOT_CONFIRM_V1` 字符串保留在原始镜像的只读
数据中，供 Bootloader 解压后识别。启动后由低优先级线程 `bootcfm` 等待
`OTA_CONFIRM_DELAY_MS`（默认 10 秒，见 `applications/config.h`）。等待期间应用主循环、
看门狗与业务模块正常运行；若在确认前崩溃或复位，Bootloader 记作一次未确认启动。
应用运行满延时后调用 `boot_state_confirm()`：

- 状态已是“已确认”：不写 Flash；
- 状态为“试运行”或尚无记录：写入“已确认”，保留镜像 CRC/时间戳；
- 状态为“待恢复出厂”：若已安装 Bootloader 版本 >= 1.1.0，说明 Bootloader 可能在
  瞬时 I/O 失败后保留了待重试请求，应用跳过确认并保留该状态；若 Bootloader 不支持
  启动状态，则把陈旧的待恢复记录清理为“已确认”。

确认写入失败时，线程按 `OTA_CONFIRM_RETRY_ATTEMPTS`（默认 3 次）与
`OTA_CONFIRM_RETRY_DELAY_MS`（默认 5 秒）重试；单次底层状态写入内部也会先重试一次
并在单槽失败时回退另一槽。串口日志输出 `application confirmed (generation N)` 或最终
失败告警。

## Bootloader 试运行与自动回滚

Bootloader 自有钩子 `applications/app_ota.c:fw_from_udisk()` 在 QBoot 释放
`download` 前执行 `applications/boot_state.c`，并通过项目自有
`applications/boot_image_check.c` 完整校验 RBL 镜像：

- 校验 RBL 头、分区边界与 `pkg_crc`；
- 按 QBoot 的 QuickLZ 块格式（4 字节大端块长度 + QuickLZ 数据）调用 QBoot 已链接的公开
  `qbt_quicklz_state_init/get_block_size/decompress` 接口逐块解压，校验解压尺寸、
  `raw_size`、`raw_crc`，并跨压缩块边界扫描确认能力标记；
- 区分镜像无效（头/CRC/解压/尺寸/raw CRC 错误）与瞬时 FAL I/O 错误。

`boot_state_prepare_boot()` 返回 `NORMAL` / `RESTORE_QUEUED` / `FAIL_CLOSED`，流程如下：

1. 若状态为“待恢复出厂”：
   - 先完整校验 `factory`（含 `total_size <= factory->len` 前置边界检查）；镜像无效时
     清除请求、记录日志并继续启动当前应用；
   - 校验通过后复制 `factory` 到 `download`（擦除覆盖 QBoot 释放标记并校验复制后的
     载荷 CRC）。带确认标记的镜像置为“试运行 1/3”并返回 `RESTORE_QUEUED`；无标记的
     旧镜像直接置为“已确认”并记录 legacy 日志；
   - 瞬时读/擦/写/校验失败时保留 `FACTORY_RESTORE` 请求并返回 `FAIL_CLOSED`，阻止
     QBoot 释放 `download`，下次启动重试恢复；
   - 状态持久化失败同样返回 `FAIL_CLOSED`。
2. 若状态为“试运行”且启动计数已达到 3：
   - 先完整校验当前 `download`。若存在与当前失败镜像不同的合法、未释放待升级镜像，
     跳过 factory 回滚并返回 `NORMAL`，由后续 `note_download()` 以新镜像重新开始试运行，
     避免覆盖并丢弃新固件；
   - 若 `factory` 有效、带确认标记且与当前未确认镜像的 CRC/时间戳相同，记录错误并跳过
     回滚复制以打断循环（`download` 已带释放标记时 QBoot 不会重复释放）；
   - `factory` 无效时记录错误并保留原试运行状态；瞬时 I/O 失败保留状态等待下次重试；
   - 回滚复制成功的镜像按是否有确认标记分别置为“试运行 1/3”或“已确认”；状态持久化
     失败返回 `FAIL_CLOSED`。
3. 若状态为“试运行”且未达上限：计数加一并写回，记录
   `boot trial N/3; waiting for application confirmation`；写入失败返回 `FAIL_CLOSED`。
4. 其他情况继续原有 USB OTA 扫描流程。
5. USB 扫描结束后 `boot_state_note_download()`（返回 `bool`）检查 `download`：若尚未
   写入 QBoot 释放标记且目标为解锁后的合法 RBL，则先完成完整 QuickLZ/raw CRC 校验；
   - 带确认标记：置为“试运行 1/3”并记录镜像 CRC/时间戳；相同镜像重复出现不重置计数；
   - 无确认标记的旧镜像：置为“已确认”，不进入试运行计数；
   - 头或载荷无效：记录日志、不写状态，由 QBoot 自身校验拒绝释放；
   - 镜像读取 I/O 失败或状态持久化失败：返回 `false`，`fw_from_udisk()` 通过
     `jump_to_app_or_reset()` 阻止 QBoot 释放 `download`（fail-closed）。

因此带确认标记的新应用最多获得 3 次启动机会；每次启动后必须在 10 秒内确认。重启后
状态为“已确认”则不再计数。旧应用/旧 factory 不参与试运行计数。校验与复制失败不会
破坏当前 `app` 分区。

## 恢复出厂入口

- Modbus 维护口寄存器 `0x0311` 仅在已安装 Bootloader 版本 >= 1.1.0 时可用：FC03 读取
  数量 1 返回能力值 1；旧 Bootloader 或版本无效时 FC03/FC06 均返回异常 `02`。
  FC06 写入值 1 调用 `boot_state_request_factory_restore()` 写入“待恢复出厂”状态，
  应答后延时约 100 ms 复位。写入或处置失败返回异常 `04`，非法值返回异常 `03`。
  维护口 `0x0310`（重启）与 `0x0311`（恢复出厂）都要求维护套接字权限；非维护连接
  返回异常，不执行破坏性动作。恢复出厂状态一旦持久化成功，即使应答发送失败也会继续
  复位，避免留下“已持久化但未复位”的陈旧请求。
- Qt 上位机「维护 → Modbus」页增加「恢复出厂固件」按钮。连接后分别探测 `0x0311`
  能力；仅板端明确报告支持时启用。确认对话框显示实际目标设备 IP；点击后弹出警告确认，
  默认/Esc 为取消；确认后只发送一次 FC06 `0x0311=1`，设备受理后断开连接等待重新上线。
  拒绝、断连或超时都会清理请求状态并提示结果未确认。

## 串口配置持久化优先级

`lince_FireExitingGuisherController/rtconfig.h` 为项目手工维护配置，已将
`FINSH_THREAD_PRIORITY` 固定为 `25`（与存储/Modbus 线程同级）。`paras_shell.c` 不再
在运行时临时修改 `current_priority`，避免 RT-Thread 互斥量优先级重算把 shell 恢复为
更高优先级；长 FlashDB 回收期间低优先级业务 AO 可继续运行。

## 已知限制

- `factory` 分区必须预先写入合法且完整的 RBL 包（可通过 TFTP `/factory/<name>.rbl`
  更新）；旧 factory 可恢复但不受自动回滚保护，完整回滚保护要求 factory 为带确认标记
  的新应用。
- 仅更新应用而不更新 Bootloader 至 >= 1.1.0 时，自确认、自动回滚与恢复出厂入口不会
  启用。
- 版图未启用 QBoot 硬件出厂按键（`QBOOT_USING_FACTORY_KEY`），恢复入口为 Modbus
  与上位机维护页。
- 自动回滚只覆盖应用自身崩溃/看门狗/复位循环；Bootloader 自身的故障不在此机制内。
- 未在实板注入真实电源掉电时序、单槽擦写失败或 QBoot release 中途掉电；相关失败
  分支由主机故障注入覆盖。
