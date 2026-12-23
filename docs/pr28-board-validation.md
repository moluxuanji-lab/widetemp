# PR #28 实板验证记录

2026-12-23，STM32F407ZE 控制板，RT-Thread 5.1.0，上位机为 `Microsoft Windows 10 专业版 10.0.19045`（64 位）。测试使用 J-Link、COM5（115200）和维护以太网 `e0`（`192.168.123.100:502` ↔ PC `192.168.123.11/24`）。

**结论**　在 PR #28 最后生产代码提交 [445e613](https://github.com/moluxuanji-lab/widetemp/commit/445e613151e23d9064b917ff8480a5bf78e4c612)（CI [51273796589](https://github.com/moluxuanji-lab/widetemp/actions/runs/51273796589) 四项作业全绿，含新增 G8 `Verify application linker wrap symbols`）上，已完成方案 B 获批的固件加固（B1、B9）、主机测试/README 收紧（B2–B5、B7 主机部分、B8、B10、B11）、双编译器构建、全套离线回归、刷前 512 KiB 片内 Flash 备份，以及仅烧录应用区（`0x08020000`，本次实板烧录 Keil `armclang` V6.24 镜像）后的启动/看门狗顺序、Modbus 与 `paras_shell.c` 串口持久化、150 秒只读轮询、Qt 桌面端联板、网口 `e0` 拔插网线和物理断电 5 秒复验。相对 PR #28 基线 `6bf12445`，**RT-Thread、FlashDB 及 HAL/libraries 第三方源码零改动**。未修改 Bootloader，未在正式参数分区执行 `paras reset`，板卡原始配置 `(65, 300, 80, 120, 0, 0, 0, 1, 8)` 保持不变。未测、已取消及延后项见文末，不在此处声称全部测试缺口已关闭。

## 版本与可复核范围

| 项 | 值 / 说明 |
| --- | --- |
| 最后生产代码提交 | `445e613151e23d9064b917ff8480a5bf78e4c612`（分支 `fix/modbus-confirm-saved-config` 上的最后代码/测试/CI 提交） |
| 代码提交远端 CI | [51273796589](https://github.com/moluxuanji-lab/widetemp/actions/runs/51273796589)：`Firmware (bootloader)`、`Firmware (application)`（含 `widetemp_config_restart_full` 与 G8 `Verify application linker wrap symbols`）、`Windows x64 desktop app`、`Verify release artifacts` **4/4 `success`** |
| 最终 head 说明 | 本文档更新提交仅修改 `docs/pr28-board-validation.md`，代码树与 `445e613` 完全一致；最终 head SHA 及对应 CI run ID 见 GitHub PR #28 正文顶部验收节（不在此处自引提交哈希） |
| 第三方源码校验 | `git diff --name-only 6bf12445..HEAD -- lince_FireExitingGuisherController/rt-thread lince_FireExitingGuisherController/packages lince_FireExitingGuisherController/libraries lince_FireExitingGuisherController-bootloader/rt-thread lince_FireExitingGuisherController-bootloader/packages` 输出为空 |
| ARM GCC 10.3.1 | `tools/dev.py app`；ROM `352520 B / 384 KB`（`89.65%`），RAM `84632 B / 128 KB`（`64.57%`） |
| GCC `rt-thread.elf` | `3570032 B`，SHA-256 `e299a43a44b4cd8d3d741b70792c6322eb2231bbb26ea45723fc98648129dd20` |
| GCC `rtthread.bin` | `356040 B`，SHA-256 `fffd80ac4c509f3ca2d58f4dea38b7fc7fcca80e4acb1da98295f0b813247532` |
| Keil `armclang` V6.24 | `tools/dev.py app-keil-build`；`Code=315882 RO-data=39150 RW-data=2096 ZI-data=81664`，`0 Error(s), 0 Warning(s)` |
| Keil `rt-thread.axf` | `2756952 B`，SHA-256 `5abf820ed9456a20788a78b4318b6bf1478563dc3c40e99282a5d89de6be6513` |
| Keil `rtthread.bin`（**本次实板烧录**） | `355424 B`，SHA-256 `98b11c4ab7a6b8a11f6e82203d2215ee37f1a1eb07108e2c02b1ced7d2598a9a` |
| 刷前 512 KiB 片内 Flash 备份 | `backup_before_planB.bin`，`524288 B`，SHA-256 `45ac640200fd01ef6dc8d003ade656e90e613f531ab1ae2d1aaf0359372afe74`（本地保留） |
| 桌面端 `Widetemp.exe` | `build/desktop23/Widetemp.exe`，SHA-256 `6e34fedb6dc224ef44de3dc9b9c54af0daf692a3fc121d44a67b35fae1781497`（`widetemp-desktop/` 自 `76ae350` 起未变更） |
| 烧录校验 | `tools/probe.py download application` 写入 `0x08020000`（Keil `355424 B`），`VerifyBin` 返回 `Verify successful.` |

符号与保护机制校验：

- `check_pvd.py`：`PVD_IRQHandler T, vector 0x0802c0b9`
- `attach.py pair application rt-thread.elf rtthread.bin`：通过
- ARM GCC `arm-none-eabi-nm` 确认（并已固化为 CI `Verify application linker wrap symbols` 步骤）：
  - `080238a0 T __wrap__fdb_write_status`
  - `0802c0c0 T __wrap__memheap_alloc`
  - `08029ac0 T paras_get_status_snapshot`
  - `08029b70 T paras_shell_commit`
- Keil `build/keil/List/rt-thread.map` 确认：
  - `paras_shell.o` 已链接 `paras_get_status_snapshot`、`paras_shell_commit` 及 `FSymTab`
  - `config_store_flashdb.o(.text.$Sub$$_fdb_write_status)` 引用 `$Super$$_fdb_write_status`、`read_status_raw`、`config_store_double_read` 与 `_fdb_get_status`
  - `drv_sram.o(.text.$Sub$$_memheap_alloc)` 引用 `$Super$$_memheap_alloc`、`rt_memheap_alloc`、`system_heap` 与 `sram_ready`
- ARM GCC `-Os` 静态栈帧（`objdump`）：`config_store_flashdb_write_production` `80 B`、`config_store_flashdb_read_production` `72 B`、`config_store_flashdb_load_state` `112 B`、`read_slot`（含内联 `scan_uncached_slots`）`216 B`。

## 相对 `36cec7d` 新增改动摘要（已合入 `445e613`）

- **B1**（`board/ports/spi_flash_init.c`）：`bounded_wr()` 在总线错误（`err != SFUD_SUCCESS`）和 `*rx == 0xff` 提前返回前也清零 `chip_erase = RT_FALSE`。
- **B9**（应用层代码卫生与注释）：
  - `config_store.c`：`config_store_double_read()` 拒绝 `out == scratch`；`config_store_cache_seed()` 清零 `pending_value`。
  - `config_store.h`：修正 `ConfigStoreSlots.read` 与 `config_store_reply` 过时注释。
  - `config_store_flashdb.c`：收紧 C99 `CONFIG_PRE_DELETE_FAILED` 枚举不冲突编译期断言并注明假设；修正 `production_keys_absent` “Boot only” 与 `write_slot` 注释。
  - `paras.c`（实际行数 **`936`** 行，修正此前文档误写的 `941` 行）：经核实，`paras_flash_thread_entry()` 对 `kv_blob_record` 与 legacy setting 的写失败已由 `fdb_write_kv_blob` 打印 `LOG_E("wr %s", key)`，若增加多键 dirty/retry 循环将改变既有重试节奏（`check_retry()`）与 fail-closed 行为，故本 PR 不修改该既有逻辑。
- **G8**（`.github/workflows/ci-pipeline.yml`）：`Firmware (application)` 新增 `Verify application linker wrap symbols` 步骤，用 `arm-none-eabi-nm` 校验 `__wrap__fdb_write_status` 与 `__wrap__memheap_alloc`。
- **主机测试与 README（B2–B5、B7 主机部分、B8、B10、B11）**：
  - `config_shadow_test.c`：补充 `out == scratch` 拒绝与 `cache_seed` 清零 `pending_value` 单测。
  - `config_flashdb_fault_test.c`：`test_gc_spi_faults`（B2）断言 `oldest_addr` 变化并新增 GC 期间读头全 `0xFF` 子项（断言 `err_hdr_writes == 0` 且重开保留有效配置）；`test_full_1mib_missing_and_pending_reads`（B3）填充至接近满库（`888 KiB`）、改用单调墙钟计时并补齐 `one_missing`/`pending_miss` 读次数断言；`test_single_cached_early_return`（B4）补读次数断言并修注释；`test_scan_uncached_bad_slots`（B5）修注释准确说明 `fdb_kv_iterate()` 过滤非 `FDB_KV_WRITE`。
  - `tests/firmware-reliability/run.py` 与 `paras.c`：纳入 `paras_get_status_snapshot` 单测（B7 主机部分：覆盖 `NULL`、锁忙返回 `false`、全字段拷贝）；补齐 `storage_suspect` 冷却分支单测（B8）。
  - `tests/firmware-reliability/storage.c`：在 `RESERVE=0` 分支加 `(void)system_heap;` 消除未用变量告警（B10），不修改 `drv_sram.c`；补充 `chip_erase` 在总线错与 `0xff` 提前返回后复位的断言。
  - `tests/modbus/config-shadow/README.md`（B11）：注明 `widetemp_config_restart_full` 已默认纳入 CTest 与 CI。

## 离线回归（`445e613`）

| 测试集 | 结果 |
| --- | --- |
| `config-shadow` CTest（MinGW GCC 15.1.0 + Ninja） | `6/6` 通过：`widetemp_config_shadow`（`0.07 s`）、`widetemp_config_flashdb`（`0.20 s`）、`widetemp_config_flashdb_faults`（`42.18 s`）、`widetemp_config_flashdb_commit`（`0.64 s`，28/28）、`widetemp_config_restart`（`10.11 s`，183 次中断保存）、`widetemp_config_restart_full`（`272.82 s`，1 MiB 86 次中断保存，`TIMEOUT 600`） |
| `widetemp_config_flashdb_faults` 关键输出 | `single-cached early return passed: single_miss=146 one_cached=297`；`GC PRE_DELETE fault observation: pre_saves=195 gc_moves=3 r1=2 reload=0 present=1 both_invalid=0 bright=52 err_hdr=0`；`GC all-FF header passed: pre=195 gc_ff_saves=4 bright=43 err_hdr=0`；`startup scan ff-header passed: oldest_changes=1 final_brightness=69`；`missing slots reads: single_miss=146 prod_missing=292 bench_missing=146 cached=10`；`write_slot FDB_SAVED_FULL / FDB_INIT_FAILED passed`；`scan_uncached_slots wrong-length & PRE_WRITE passed`；`PRE_DELETE failed reopen & GC passed: oldest_changes=1 final=79`；`guarded cache/slot mismatch (FlashDB) passed`；`status double-read error/mismatch passed`；`double all-FF payload rejected as IO_ERROR passed` |
| 1 MiB 接近满库（`888 KiB`）单调墙钟读数 | `single_miss=31984 (118.86ms)`、`both_missing=64444 (241.57ms)`、`one_missing=64450 (242.18ms)`、`both_cached=132 (0.45ms)`、`pending_miss=31985 (120.30ms)` |
| `python -W error tests/firmware-reliability/run.py` | 全部通过：`storage`（`RESERVE=8192/0, RT_ALIGN_SIZE=8`，零 `system_heap` 告警，含 B1 总线错与 `0xff` 复位断言）、`pvd`、`paras`（含 B7 `check_status_snapshot` 与 B8 `storage_suspect` 冷却）、`can` |
| `tools/test_dev_tasks.py` / `test_dev_guards.py` / `test_release_assets.py` | 全部通过（`test_release_assets.py` `23/23`，校验修改后的 `ci-pipeline.yml`） |
| `tests/usb-host/run.py` / `server_counters_test.py` | 全部通过 |
| `tests/tftp-policy` CTest / `tests/firmware-core` CTest | `1/1`（`0.07 s`）与 `1/1`（`0.08 s`）通过 |

## 实板验收（`445e613`，Keil `armclang` V6.24 镜像）

### 1. 启动扫描与看门狗顺序

| 轮次 | W25Q01 / `syswatch` 启动 | `FlashDB` 与配置加载完成 | 间隔 | 日志摘要 |
| --- | --- | --- | --- | --- |
| `boot1_445e613.log` | `21:42:48` | `21:42:54` | `6 s`（> 5 s IWDG） | `production configuration loaded`，无错误 |
| `boot2_445e613.log` | `21:43:08` | ~`21:43:14` | ~`6 s` | `after_reboot_9=(65,300,80,120,0,0,0,1,9)` |
| `boot3_445e613.log` | `21:43:26` | `21:43:32` | `6 s`（> 5 s IWDG） | `reboot=301 rt=17484 ft=17462`，`production configuration loaded` |
| 物理冷启动 | `21:48:29` | `21:48:35` | `6 s`（> 5 s IWDG） | 单次 Qboot 跳转，`reboot=302 rt=17488 ft=17466`，无 KV 错误 / HardFault / RT_ASSERT / WDT 复位 |

### 2. Modbus TCP 与串口 `paras_shell.c` 持久化

- 基线：`ver=(1,10000,1,1,0,0)`，`up1=(0,11) -> up2=(0,12)`，`det_len=42`，`cfg0=(65,300,80,120,0,0,0,1,8)`，`diag0=(0,6,0,0)`。
- 非法请求保护：`FC03 0x0110 cnt=1` → `8303`；`FC16 0x0110 bright=101` → `9003`；`diag1=(0,9,0,2)`。
- `FC16` 写亮度 `8 → 9`：`36.4 ms`，立即读回与 `COM5` 显示 `9%`；`reboot` 后 `after_reboot_9=(65,300,80,120,0,0,0,1,9)`。
- 串口 `paras_shell.c`：`paras set bright 65543` → `Invalid key, value or parameter combination.`；`paras set bright 8` → `Configuration saved; live update posted.`、`bright->8%`，立即读回 `8`；`reboot` 后 `Reboot:302`、`Bright:8%`、`after_reboot_8=(65,300,80,120,0,0,0,1,8)`。

### 3. 150 秒只读轮询

执行 `tests/modbus/board_poll.py 192.168.123.100`：

- `requests=1068 peak=0.0017s busy_recoveries=0`（退出码 `0`，无重启）。
- 窗口内 `Run: 12d03:24 -> 12d03:26`、`Flt: 12d03:02 -> 12d03:04`（确认 `pflash` 正常写入运行历史）。
- 轮询后 `diag_post=(0,1070,0,0)`（零异常），`cfg_post=(65,300,80,120,0,0,0,1,8)`。

### 4. Qt 桌面端（`Widetemp.exe`）联板

- 未读保护：`snapshot='尚未读取设备'`，`read_en=True`，`write_en=False`，`restore_en=False`。
- 在线状态与断开：`在线，数据有效`、`192.168.123.100`、`应用固件 10000`、`Bootloader 1.0.0`，运行时间 `206`（`15:19:05`）→ `208`（`15:19:09`）；断开后清空为 `—` / `未读取`。
- 整组配置读写：读取成功（`write_en=True`）；写 `9%` → `整组配置已保存并读回确认。` 且 `COM5` `Bright:9%`；写回 `8%` → `整组配置已保存并读回确认。` 且 `COM5` `Bright:8%`。
- 联板后核对：`diag=(1089, 0)`（零异常），`cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8)`。

### 5. 以太网 `e0` 拔插网线

- `READY wall=15:19:30.583 uptime=230s cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8) diag=(1093, 0)`。
- `DROP wall=15:19:45.628 last_uptime=243s TimeoutError`（`COM5`：`01-01 21:47:26 I/drv.emac: link down`）。
- `RECOVERED wall=15:20:08.215 downtime=22.59s uptime=243->268s restarted=False cfg_unchanged=True max_lat_before=0.50ms max_lat_after=0.69ms diag_after=(1154, 0)`。

### 6. 物理断电约 5 秒

- `READY wall=15:20:21.331 uptime=281s cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8)`。
- `DROP wall=15:20:34.962 last_uptime=294s ConnectionResetError`（`COM5`：`01-01 21:48:17 I/drv.emac: link down`）。
- 冷启动日志：单次 `Jump to application running ...`、`sram init success`、`21:48:29` W25Q01/`syswatch` → `21:48:35` `FlashDB` / `reboot=302 rt=17488 ft=17466` / `production configuration loaded`。
- `RECOVERED wall=15:21:48.235 outage=73.27s uptime=294->11s cold_reboot=True cfg_unchanged=True diag_after=(7, 0)`（零异常）。

### 7. 堆、栈与最终板端状态

| 线程 | 优先级 | 栈大小 | 峰值占用（轮询前 / 轮询后） |
| --- | --- | --- | --- |
| `mbuptime` | 25 | 3072 B | `32%` / `32%` |
| `pflash` | 25 | 2560 B | `42%` / `42%` |
| `syswatch` | 0 | 1024 B | `38%` / `38%` |
| `Paras` | 23 | 1024 B | `21%` / `21%` |
| `tshell` | 20 | 4096 B | `12%` / `12%` |

- 堆统计：`sram` 总计 `1048576 B`（峰值 `24896`–`25224 B`，可用 `1023768`–`1023840 B`）；片内 `heap` 总计 `47312 B`（峰值 `39080`–`39088 B`，可用 `10280`–`10976 B`，高于 `8192 B` 预留阈值）。
- 最终状态：`Reboot:303`、`Bright:8%`、`Run:12d03:30`、`Flt:12d03:08`、`sram` 可用 `1023800 B`、片内 `heap` 可用 `10280 B`、`cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8)`。

## 未测项、已取消项、受限项与历史版本索引

- **已取消**：示波器同步测量电源跌落、持续低压、外存先掉电下的 NRST、PVD 与输出状态（现场无示波器设备，经用户确认取消）。
- **未在 `445e613` 正式分区重测**：
  - 强制填满正式分区触发最深 GC 与 `pending-verification` 实板栈高水位（保护正式参数区寿命与数据；主机已由 `widetemp_config_restart_full` 与 `test_full_1mib_missing_and_pending_reads` 覆盖）。
  - 满 1 MiB 单槽缺失实板启动延迟与实板注入 SPI 故障复测 `1000 ms` 冷却/`storage_suspect`（主机已覆盖）。
  - Windows 10 S3 休眠唤醒两轮仅在历史提交 `af26a52` 执行通过（同一 `Widetemp.exe`，SHA-256 `6e34fedb6dc224ef44de3dc9b9c54af0daf692a3fc121d44a67b35fae1781497`，`widetemp-desktop/` 自 `76ae350` 未变更）。
- **受第三方源码约束或既有逻辑延后（不阻断本 PR，未修改 RT-Thread/FlashDB）**：
  - Residual Risks `R3`（FlashDB 查询与枚举同时漏查不可自证）、`R5`（FlashDB 私有头/`0x7e` 耦合，已加编译期断言缓解）、`R6(b)`（vendored `move_kv()` 忽略 `CONFIG_PRE_DELETE_FAILED`）、`R7` IAR 部分、`R10`（确认后 FC03 走缓存设计取舍）、`R11`（`rt_realloc` 原地增长未受水位检查且应用无调用）、`R4`/`G2`（HAL 板级初始化失败路径未主机桩化）、`G18`（主机未运行真实 `rt_free`/`rt_realloc`）、`paras_get_status_snapshot()` 锁域与既有 `paras_flash_thread_entry()` 无额外 retry。
- **历史提交（仅供对照，不作为当前 head 验收依据）**：
  - `520dbcbf655a9509524177caffde8697fdab2274`（历史 CI `51221046799`）
  - `af26a523e43acd94a1f49e882cc3d5ea54ed781c`（历史 CI `51225826507`，首次完成实板 + Qt + S3 休眠唤醒）
  - `5ab9d06efa9040e0d89a98444daf78f1e4dd1f37`（历史 CI `51234218413`，ZCode 初审 `7979281207`）
  - `36cec7dd522f650a0fd66d6adf0ac647ad94a59a`（历史 CI `51252417920`，GCC 实板复验）
  - `4cd5d234c802ef54c37bde441b45a86137f6fcd1`（历史 CI `51263183364`，ZCode 二审 `7983028367`）
