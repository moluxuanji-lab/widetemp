# OTA 启动自确认、自动回滚与恢复出厂固件

本功能解决两类现场问题：OTA 后应用只要能通过向量表检查但启动即崩溃时会无限重启；
以及现场没有串口时无法触发 Bootloader 从 `factory` 分区恢复应用。实现只修改项目自有
的 `applications/` 与配置层，不改动 QBoot、RT-Thread、FlashDB 等第三方源码。

## 启动状态存储

应用与 Bootloader 共用 `system` 分区起始的前两个 4 KB 扇区（槽 0/1），各保存一条
24 字节定长记录，布局同时定义在应用与 Bootloader 的 `applications/boot_state.h`，
两端必须保持一致：

| 偏移 | 内容 |
| --- | --- |
| 0..3 | magic `0x57544253`，落盘小端字节 `53 42 54 57`（ASCII `SBTW`） |
| 4..5 | 版本 1 |
| 6 | 模式：`0`=已确认，`1`=试运行，`2`=待恢复出厂 |
| 7 | 试运行启动计数（模式 1 时为 1..3） |
| 8..11 | 代次（每次写入递增） |
| 12..15 | 待确认/已确认镜像的 RBL `pkg_crc` |
| 16..19 | 待确认/已确认镜像的 RBL `time_stamp` |
| 20..23 | 前 20 字节的 IEEE CRC-32 |

应用与 Bootloader 各自实现槽读写逻辑：写入总是先擦除非当前最新槽，再写入并读回校验；
单次失败在同一槽重试一次。已有有效记录时始终保留最新槽，另一槽持续失败则返回失败。
仅当两个槽的记录区都为全 FF 时允许按空白分区初始化。槽读取和写后回读采用不同填充值双读。
短读、读失败或两次内容不同按 I/O 错误处理。没有有效记录且至少一槽损坏时停止启动，需维护恢复。
一槽损坏时保留另一有效槽。旧确认记录不能证明不同镜像已确认。

## 应用自确认

应用启动后由低优先级线程 `bootcfm` 等待 `OTA_CONFIRM_DELAY_MS`（默认 10 秒，见
`applications/config.h`）。等待期间应用主循环、看门狗与业务模块正常运行；若在确认前
崩溃或复位，Bootloader 记作一次未确认启动。应用运行满延时后调用
`boot_state_confirm()`：

- 状态已是“已确认”时仍核对镜像身份，不匹配返回失败，不写 Flash。无镜像标识的初始记录要求 download 首字全 FF。
- 试运行须核对 download 头 CRC、包 CRC 标识、时间戳和 QBoot 释放标记，匹配才允许确认。
  试运行期间不接受手动恢复请求，避免覆盖试运行计数。
- 无记录时仅在 download 首字为全 FF 时允许初始化确认记录。
- 状态为“待恢复出厂”：不确认，等待 Bootloader 执行恢复。

确认写入失败时，线程按 `OTA_CONFIRM_RETRY_ATTEMPTS`（默认 3 次）与
`OTA_CONFIRM_RETRY_DELAY_MS`（默认 5 秒）重试；单次底层状态写入内部也会先重试一次，不得擦除最新有效槽。串口日志输出 `application confirmed (generation N)` 或最终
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

`boot_state_prepare_boot()` 返回 `NORMAL` / `RESTORE_QUEUED` / `FAIL_CLOSED` /
`DOWNLOAD_PENDING`，流程如下：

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
     跳过 factory 回滚并返回 `DOWNLOAD_PENDING`；调用方必须跳过 USB 扫描，避免 U 盘中的
     旧失败或损坏候选覆盖已选镜像，再由后续 `note_download()` 以新镜像重新开始试运行；
   - 回滚时校验并复制 `factory` 到 `download`，状态置为新的“试运行 1/3”；
   - factory 无效、读写失败或回滚复制失败时保留试运行状态，禁止跳转当前应用，延时复位重试。
   - 状态持久化失败返回 `FAIL_CLOSED`。
3. 若状态为“试运行”且未达上限：计数加一并写回，记录
   `boot trial N/3; waiting for application confirmation`；写入失败返回 `FAIL_CLOSED`。
4. 其他情况继续原有 USB OTA 扫描流程。每个 U 盘候选在擦除 `download` 前先完成完整
   RBL 头、包 CRC、QuickLZ 解压、raw size 和 raw CRC 校验；失败候选直接跳过，不覆盖当前
   镜像。
5. USB 扫描结束后（3/3 保留已选待升级镜像时跳过扫描）`boot_state_note_download()`（返回
   `bool`）检查 `download`：若尚未写入 QBoot 释放标记且目标为合法 RBL，则先完成完整
   QuickLZ/raw CRC 校验；通过后置为“试运行 1/3”并记录镜像 CRC/时间戳（相同镜像重复出现
   不重置计数）。非法头交由分区审计处理。
   完整载荷校验失败直接阻止释放。已有释放标记但没有匹配启动记录时禁止直接启动当前应用。
   若一槽损坏且另一槽为不同镜像的旧确认记录，Bootloader 完整复核已释放镜像，
   将已发生的首次启动计入次数，持久化试运行 2/3 成功后才继续。随后仍未确认时进入 3/3 和回滚流程。
   镜像损坏、读错或无法持久化均禁止跳转，不擦除旧确认槽。
   外置 NOR 不可用或启动槽读取 I/O 失败时同样禁止跳转，延时复位重试。永久故障可能导致
   反复复位，需维修或通过 J-Link 恢复。

新应用最多获得 3 次试运行机会，正常启动满 10 秒后开始确认。重启后状态为“已确认”
则不再计数。校验与复制失败不会破坏当前 `app` 分区。

## 恢复出厂入口

- Modbus 维护口寄存器 `0x0311`：FC03 读取数量 1 返回能力值 1；FC06 写入值 1 调用
  `boot_state_request_factory_restore()` 写入“待恢复出厂”状态，应答后延时约 100 ms
  后提交受控复位请求。写入或处置失败返回异常 `04`，非法值返回异常 `03`。维护口 `0x0310`（重启）与
  `0x0311`（恢复出厂）都要求维护套接字权限；非维护连接返回异常，不执行破坏性动作。
  恢复出厂状态一旦持久化成功，即使应答发送失败也会继续复位，避免留下“已持久化但未
  复位”的陈旧请求。
- Qt 上位机「维护 → Modbus」页增加「恢复出厂固件」按钮。连接后探测 `0x0311` 能力；
  自动重连重新探测，旧固件拒绝或探测时断连则等手动重连。仅能力值 1 启用。确认对话框显示实际目标设备 IP；点击后弹出警告确认，默认/Esc
  为取消；确认后只发送一次 FC06 `0x0311=1`，设备受理后断开连接等待重新上线。
  重启与恢复出厂请求互斥：任一操作已确认并等待应答时，另一入口禁用且不得排队第二个
  破坏性请求。
  收到异常应答时提示设备忙或拒绝原因，在当前连接重新读取能力。仅人工再次确认才发送新命令。
  断连或超时则提示结果未确认，需重新连接核实。

## 受控复位前的存储同步与 5 秒上限

TFTP 升级、维护口重启和恢复出厂、BTN1 长按以及 FinSH 的 `reboot` 均向 `pflash` 投递复位请求。
FinSH 入口通过 GCC 链接包装或 Keil 函数替换接入，异常及看门狗复位不等待存储。
TFTP 的 1 秒和 Modbus/按键的 100 ms 仅为提交请求前的延时。收到应答后不要立刻断电。
TFTP 从取得写入资格到擦写、校验完成一直与外部复位互斥。忙时两条维护口复位命令返回
异常 06，BTN1 和 FinSH 记录忙并返回。Modbus 在持久化或发送应答前预留复位，预留期间禁止
新 TFTP 写入。下载成功后 TFTP 在同一临界区内释放写入资格并预留复位。
完成预留阶段后启动 5 秒一次性硬件定时器，入口延时计入该上限，重复请求不会延长截止时间。

1. `pflash` 完成当前 FlashDB 操作，处理已排队的快照。统计写入失败或加载历史失败时，
   等待约一秒并重试。历史恢复和首次写入各有一次重试机会。若重试仍失败，记录未保存告警，允许复位以保留故障恢复能力。
   该情况下可能丢失最后一次增量。历史不可读时不写默认值覆盖原记录。
2. 尝试取得配置数据库、快照和启动状态锁，并确认没有待写事件和正在进行的 TFTP 写入或升级。
   任一条件未满足时释放锁，延迟 100 ms 再检查。
3. 最终检查期间持锁并禁止线程切换，直到调用硬件复位。外部掉电、硬件 RESET、低压和
   异常复位仍可能留下未提交的记录，启动恢复时由 FlashDB 选择有效值。
4. 若 5 秒内未完成同步，硬件定时器独立于 `pflash` 线程和调度器触发，将诊断标记写入
   RTC 备份寄存器 `BKP19R` 后直接硬件复位；下次应用初始化清标记并记录
   `forced reboot: storage sync deadline expired or timer unavailable`。存储被长 GC
   或故障阻塞时仍能按上限复位；未完成的统计写入可能丢失最后一次增量，FlashDB 启动时
   保留上一条有效记录。定时器启动失败时也经 `__real_rt_hw_cpu_reset()` 直接复位，避免在 FinSH 线程再次进入包装函数。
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
  单槽写失败保护和 Bootloader 单次异常复位。仍不覆盖 Bootloader 永久损坏或所有
  器件在极端电压/温度下的时序边界。
  详见[实板验证记录](../issue64-83-82-78-board-validation.md)。
