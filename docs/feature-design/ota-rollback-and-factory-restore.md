# OTA 启动自确认、自动回滚与恢复出厂固件

本功能解决两类现场问题：OTA 后应用只要能通过向量表检查但启动即崩溃时会无限重启；
以及现场没有串口时无法触发 Bootloader 从 `factory` 分区恢复应用。实现只修改项目自有
的 `applications/`、`shared/` 与配置层，不改动 QBoot、RT-Thread、FlashDB 等第三方源码。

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

应用与 Bootloader 各自实现槽读写逻辑：写入总是先擦除非当前最新槽，再写入并读回校验；
单次失败会在同一槽重试一次，仍失败时记录告警并回退覆盖当前槽（两个槽均失败则返回
失败）。最近槽损坏时回退到另一有效槽；分区为空或两条记录都无效时按“已确认”处理。

## 应用自确认

应用启动后由低优先级线程 `bootcfm` 等待 `OTA_CONFIRM_DELAY_MS`（默认 10 秒，见
`applications/config.h`）。等待期间应用主循环、看门狗与业务模块正常运行；若在确认前
崩溃或复位，Bootloader 记作一次未确认启动。应用运行满延时后调用
`boot_state_confirm()`：

- 状态已是“已确认”：不写 Flash；
- 状态为“试运行”或尚无记录：写入“已确认”，保留镜像 CRC/时间戳；
- 状态为“待恢复出厂”：不确认，等待 Bootloader 执行恢复。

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
  `raw_size`、`raw_crc`；
- 区分镜像无效（头/CRC/解压/尺寸/raw CRC 错误）与瞬时 FAL I/O 错误。

`boot_state_prepare_boot()` 返回 `NORMAL` / `RESTORE_QUEUED` / `FAIL_CLOSED`，流程如下：

1. 若状态为“待恢复出厂”：
   - 先完整校验 `factory`（含 `total_size <= factory->len` 前置边界检查）；镜像无效时
     清除请求、记录日志并继续启动当前应用；
   - 校验通过后复制 `factory` 到 `download`（擦除覆盖 QBoot 释放标记并校验复制后的
     载荷 CRC），状态置为“试运行 1/3”并返回 `RESTORE_QUEUED`；
   - 瞬时读/擦/写/校验失败时保留 `FACTORY_RESTORE` 请求并返回 `FAIL_CLOSED`，阻止
     QBoot 释放 `download`，下次启动重试恢复；
   - 状态持久化失败同样返回 `FAIL_CLOSED`。
2. 若状态为“试运行”且启动计数已达到 3：
   - 先完整校验当前 `download`。若存在与当前失败镜像不同的合法、未释放待升级镜像，
     跳过 factory 回滚并返回 `NORMAL`，由后续 `note_download()` 以新镜像重新开始试运行，
     避免覆盖并丢弃新固件；
   - 回滚时校验并复制 `factory` 到 `download`，状态置为新的“试运行 1/3”；
   - `factory` 无效时记录错误并保留原试运行状态；瞬时 I/O 失败保留状态等待下次重试；
   - 状态持久化失败返回 `FAIL_CLOSED`。
3. 若状态为“试运行”且未达上限：计数加一并写回，记录
   `boot trial N/3; waiting for application confirmation`；写入失败返回 `FAIL_CLOSED`。
4. 其他情况继续原有 USB OTA 扫描流程。
5. USB 扫描结束后 `boot_state_note_download()`（返回 `bool`）检查 `download`：若尚未
   写入 QBoot 释放标记且目标为合法 RBL，则先完成完整 QuickLZ/raw CRC 校验；通过后置为
   “试运行 1/3”并记录镜像 CRC/时间戳（相同镜像重复出现不重置计数）。头或载荷无效时
   记录日志、不写状态，由 QBoot 自身校验拒绝释放；镜像读取 I/O 失败或状态持久化失败
   返回 `false`，`fw_from_udisk()` 通过 `jump_to_app_or_reset()` 阻止 QBoot 释放
   `download`（fail-closed）。

因此新应用最多获得 3 次启动机会；每次启动后必须在 10 秒内确认。重启后状态为“已确认”
则不再计数。校验与复制失败不会破坏当前 `app` 分区。

## 恢复出厂入口

- Modbus 维护口寄存器 `0x0311`：FC03 读取数量 1 返回能力值 1；FC06 写入值 1 调用
  `boot_state_request_factory_restore()` 写入“待恢复出厂”状态，应答后延时约 100 ms
  后提交受控复位请求。写入或处置失败返回异常 `04`，非法值返回异常 `03`。维护口 `0x0310`（重启）与
  `0x0311`（恢复出厂）都要求维护套接字权限；非维护连接返回异常，不执行破坏性动作。
  恢复出厂状态一旦持久化成功，即使应答发送失败也会继续复位，避免留下“已持久化但未
  复位”的陈旧请求。
- Qt 上位机「维护 → Modbus」页增加「恢复出厂固件」按钮。连接后探测 `0x0311` 能力；
  仅板端明确报告支持时启用。确认对话框显示实际目标设备 IP；点击后弹出警告确认，默认/Esc
  为取消；确认后只发送一次 FC06 `0x0311=1`，设备受理后断开连接等待重新上线。拒绝、
  断连或超时都会清理请求状态并提示结果未确认。

## 受控复位前的存储同步与 5 秒上限

TFTP 升级、维护口重启和恢复出厂、BTN1 长按以及 FinSH 的 `reboot` 均向 `pflash` 投递复位请求。
FinSH 入口通过 GCC 链接包装或 Keil 函数替换接入，异常及看门狗复位不等待存储。
TFTP 的 1 秒和 Modbus/按键的 100 ms 仅为提交请求前的延时。收到应答后不要立刻断电。
首次受理复位请求时即启动 5 秒一次性硬件定时器，入口延时计入该上限，重复请求不会延长截止时间。

1. `pflash` 完成当前 FlashDB 操作，处理已排队的快照。统计写入失败或加载历史失败时，
   等待约一秒并重试。若重试仍失败，记录未保存告警，允许复位以保留故障恢复能力。
   该情况下可能丢失最后一次增量。历史不可读时不写默认值覆盖原记录。
2. 尝试取得配置数据库、快照和启动状态锁，并确认没有待写事件和正在进行的 TFTP 写入或升级。
   任一条件未满足时释放锁，延迟 100 ms 再检查。
3. 最终检查期间持锁并禁止线程切换，直到调用硬件复位。外部掉电、硬件 RESET、低压和
   异常复位仍可能留下未提交的记录，启动恢复时由 FlashDB 选择有效值。
4. 若 5 秒内未完成同步，硬件定时器独立于 `pflash` 线程和调度器触发，将诊断标记写入
   RTC 备份寄存器 `BKP19R` 后直接硬件复位；下次应用初始化清标记并记录
   `forced reboot: storage sync deadline expired or timer unavailable`。存储被长 GC
   或故障阻塞时仍能按上限复位；未完成的统计写入可能丢失最后一次增量，FlashDB 启动时
   保留上一条有效记录。若定时器启动失败则立即复位。
5. 硬件 RESET、掉电和看门狗复位不等待存储同步。用户已确认此类场景最多丢失最后一次
   运行统计增量为可接受，FlashDB 保留上一条有效记录；这不改变受控复位路径的 5 秒同步
   上限。

## 串口配置持久化优先级

`lince_FireExitingGuisherController/rtconfig.h` 为项目手工维护配置，已将
`FINSH_THREAD_PRIORITY` 固定为 `25`（与存储/Modbus 线程同级）。`paras_shell.c` 不再
在运行时临时修改 `current_priority`，避免 RT-Thread 互斥量优先级重算把 shell 恢复为
更高优先级；长 FlashDB 回收期间低优先级业务 AO 可继续运行。

## 已知限制

- `factory` 分区必须预先写入合法且完整的 RBL 包（可通过 TFTP `/factory/<name>.rbl`
  更新），否则恢复出厂与回滚无法替换应用。
- 版图未启用 QBoot 硬件出厂按键（`QBOOT_USING_FACTORY_KEY`），恢复入口为 Modbus
  与上位机维护页。
- 自动回滚只覆盖应用自身崩溃/看门狗/复位循环；Bootloader 自身的故障不在此机制内。
- 隔离台架已验证正常运行断电、QBoot 写入块之间断电、W25Q01 页编程/擦除瞬间断电、
  单槽写失败回退和 Bootloader 单次异常复位。仍不覆盖 Bootloader 永久损坏或所有
  器件在极端电压/温度下的时序边界。
  详见[实板验证记录](../issue64-83-82-78-board-validation.md)。
