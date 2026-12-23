# PR #28 实板验证记录

2026-12-23，STM32F407ZE 控制板，RT-Thread 5.1.0，上位机为 `Microsoft Windows 10 专业版 10.0.19045`（64 位）。测试使用 J-Link、COM5（115200）和维护以太网 `e0`（`192.168.123.100:502` ↔ PC `192.168.123.11/24`）。

**结论**　在 PR #28 最新生产代码提交 [36cec7d](https://github.com/moluxuanji-lab/widetemp/commit/36cec7dd522f650a0fd66d6adf0ac647ad94a59a)（CI [51252417920](https://github.com/moluxuanji-lab/widetemp/actions/runs/51252417920) 四项作业全绿）上，完成所有已批准的后续加固/重构/测试缺口补齐、双编译器构建、全套离线回归（含 1 MiB GC 重启重放纳入 CTest）、仅烧录应用区（`0x08020000`）后的实板启动/看门狗顺序、Modbus 与 `paras_shell.c` 串口持久化、150 秒只读轮询、Qt 桌面端联板、网口 `e0` 拔插网线及物理断电 5 秒复验。相对 PR #28 基线 `6bf12445`，**RT-Thread、FlashDB 及 HAL/libraries 第三方源码零改动**。未修改 Bootloader，未在正式参数分区执行 `paras reset`，板卡原始配置 `(65, 300, 80, 120, 0, 0, 0, 1, 8)` 保持不变。

## 版本与可复核范围

| 项 | 值 / 说明 |
| --- | --- |
| 当前验收代码提交 | `36cec7dd522f650a0fd66d6adf0ac647ad94a59a`（分支 `review28` → `origin/fix/modbus-confirm-saved-config`） |
| 远端 CI（代码提交） | [51252417920](https://github.com/moluxuanji-lab/widetemp/actions/runs/51252417920)：`Firmware (bootloader)`、`Firmware (application)`（含 `widetemp_config_restart_full`）、`Windows x64 desktop app`、`Verify release artifacts` **4/4 `success`** |
| 本文档后续提交说明 | 本文档提交仅修改 `docs/pr28-board-validation.md`，不含代码变更；其对应 head 与 CI 以 PR 顶部验收节为准 |
| 第三方源码校验 | `git diff --name-only 6bf12445 -- lince_FireExitingGuisherController/rt-thread lince_FireExitingGuisherController/packages lince_FireExitingGuisherController/libraries lince_FireExitingGuisherController-bootloader/rt-thread lince_FireExitingGuisherController-bootloader/packages` 输出为空 |
| ARM GCC 10.3.1 | `tools/dev.py app`；ROM `352496 B / 384 KB`（`89.64%`），RAM `84632 B / 128 KB`（`64.57%`） |
| `rt-thread.elf` | `3569880 B`，SHA-256 `447a1a89f391ee05f67bc660d129b3ddb331b183968eeff3b191c649f2cd4fbc` |
| `rtthread.bin` | `356016 B`，SHA-256 `d5141203dbe1263e78852622c6d6a762d6ef51c4a390f1dc5f61bfc026dfae24` |
| Keil `armclang` V6.24 | `tools/dev.py app-keil-build`；`Code=315850 RO-data=39150 RW-data=2096 ZI-data=81664`，`0 Error(s), 0 Warning(s)` |
| 桌面端 `Widetemp.exe` | `build/desktop23/Widetemp.exe`，SHA-256 `6e34fedb6dc224ef44de3dc9b9c54af0daf692a3fc121d44a67b35fae1781497`（`widetemp-desktop/` 自 `76ae350` 起未变更） |
| 烧录校验 | `tools/probe.py download application` 写入 `0x08020000`（`356016 B`），`VerifyBin` 返回 `Verify successful.` |

符号与保护机制校验（含 Residual Risk #7 补充）：

- `check_pvd.py`：`PVD_IRQHandler T, vector 0x0802c0a9`
- `attach.py pair application rt-thread.elf rtthread.bin`：通过
- ARM GCC `arm-none-eabi-nm` 确认：
  - `0802388c T __wrap__fdb_write_status`
  - `0802c0b0 T __wrap__memheap_alloc`
  - `08029ab0 T paras_get_status_snapshot`
  - `08029b60 T paras_shell_commit`
- Keil `build/keil/List/rt-thread.map` 确认：
  - `paras_shell.o` 已链接 `paras_get_status_snapshot`、`paras_shell_commit` 及 `FSymTab`
  - `config_store_flashdb.o(.text.$Sub$$_fdb_write_status)` 引用 `$Super$$_fdb_write_status`、`read_status_raw`、`config_store_double_read` 与 `_fdb_get_status`
  - `drv_sram.o(.text.$Sub$$_memheap_alloc)` 引用 `$Super$$_memheap_alloc`、`rt_memheap_alloc`、`system_heap` 与 `sram_ready`
- ARM GCC `-Os` 静态栈帧（`objdump`）：`config_store_flashdb_write_production` `80 B`、`config_store_flashdb_read_production` `72 B`、`config_store_flashdb_load_state` `112 B`、`read_slot`（含内联 `scan_uncached_slots`）`216 B`（已将 `FlashdbSlots.scanned[2]` 从完整 `struct fdb_kv` 精简为 `ScannedSlot`）。

## 相对 `af26a52` 新增代码加固与重构（已合入 `36cec7d`）

- **`.config` 同步**（Risk #1）：补充 `CONFIG_BSP_SRAM_HEAP_RESERVE=8192`，与 `rtconfig.h` 及 Kconfig 默认值一致。
- **`bounded_wr()` 擦除超时复位**（Risk #2）：在 `board/ports/spi_flash_init.c` 的状态轮询完成和超时返回前清零 `chip_erase = RT_FALSE`。
- **共享双读与全 `0xFF` 校验**（Risk #13、#1 跟进）：在 `config_store.h`/`.c` 提取 `config_store_double_read()` 与 `config_store_is_all_ff()`，供 `kv_status_is_pre_write()`、`read_slot()` 与 `fdb_read_kv_blob()` 复用；`read_slot()` 对两次均读回全 `0xFF` 的载荷返回 `-1`（`CONFIG_STORE_IO_ERROR`），不再误作损坏槽回退旧槽。
- **`CONFIG_PRE_DELETE_FAILED` 编译期保护与 `ScannedSlot` 瘦身**（Risk #16）：C99 兼容断言 `CONFIG_PRE_DELETE_FAILED > FDB_INIT_FAILED`；`FlashdbSlots.scanned[2]` 改为精简 `ScannedSlot`。
- **写前前置条件失败标记 `storage_suspect`**（Risk #6a）：`config_store_flashdb_write_production()` 在未发起写（`verify_mask == 0`）却返回 `CONFIG_STORE_IO_ERROR` 时置位 `storage_suspect`；后续 `read_production()` 重查存储并核对一致后方才清除。
- **待确认/可疑态 FC03 重查冷却**（Risk #15）：`paras.c` 仅在 `verify_pending || storage_suspect` 下、前一次失败的 FC03 重查后 `1000 ms` 内跳过重复 FlashDB 扫描；写失败后的首次 FC03 仍立即重查。
- **拆分 `paras_shell.c`**（Risk #12）：将 MSH 命令移至 `paras_shell.c` 与 `paras_internal.h`（已加入 Keil `project.uvprojx`），`paras.c` 从 `1021` 行降至 `941` 行。
- **拆分故障测试文件**（Risk #14）：拆分为 `config_flashdb_test_common.h`、精简 `config_flashdb_test.c`（无故障包装宏）及 `config_flashdb_fault_test.c`；`CMakeLists.txt` 分离 `config_flashdb_host` 与 `config_flashdb_fault_host`，并新增 `widetemp_config_restart_full`（`TIMEOUT 600`）纳入 CI（Gap #19）。

## 离线回归（`36cec7d`）

| 测试集 | 结果 |
| --- | --- |
| `config-shadow` CTest（MinGW GCC 15.1.0 + Ninja） | `6/6` 通过：`widetemp_config_shadow`（`0.01 s`）、`widetemp_config_flashdb`（`0.07 s`）、`widetemp_config_flashdb_faults`（`20.03 s`）、`widetemp_config_flashdb_commit`（`0.56 s`，28/28）、`widetemp_config_restart`（`9.21 s`，183 次中断保存）、`widetemp_config_restart_full`（`271.22 s`，1 MiB 86 次中断保存，`TIMEOUT 600`） |
| `widetemp_config_flashdb_faults` 关键输出 | `startup scan ff-header passed: oldest_changes=1 final_brightness=69`；`missing slots reads: single_miss=146 prod_missing=292 bench_missing=146 cached=10`；`single-cached early return & peer check passed`；`write_slot FDB_SAVED_FULL / FDB_INIT_FAILED passed`；`scan_uncached_slots wrong-length & PRE_WRITE passed`；`PRE_DELETE failed reopen & GC passed: oldest_changes=1 final=79`；`GC fault observation: pre_saves=195 r1=2 reload=0 present=1 both_invalid=0 bright=52 err_hdr=0`；`guarded cache/slot mismatch (FlashDB) passed`；`status double-read error/mismatch passed`；`double all-FF payload rejected as IO_ERROR passed` |
| 1 MiB（256 扇区）读次数与耗时实测 | `single_miss=11568 (51.0ms)`、`both_missing=23578 (104.0ms)`、`one_missing=23584 (105.0ms)`、`both_cached=121 (0.0ms)`、`pending_miss=11549 (50.0ms)`（真实删除 `cfg_v1_0` 并保持 `cfg_v1_1` 缓存触发完整 256 扇区扫描） |
| `python -W error tests/firmware-reliability/run.py` | 全部通过：`storage`（`BSP_SRAM_HEAP_RESERVE=8192, RT_ALIGN_SIZE=8` 与 `RESERVE=0, RT_ALIGN_SIZE=8`，含 `sram_ready=false`、`chip_erase` 完成后及非 status 命令后复位、`system_heap` 递归守卫、锁深度/free）、`pvd`、`paras`（新增 Gap #1/#6/#9/#22 及 Risk #15 冷却实测，使用 `-Wl,--wrap=fdb_kv_set_blob -Wl,--wrap=fdb_blob_read`）、`can` |
| `tools/test_dev_tasks.py` / `test_dev_guards.py` / `test_release_assets.py` | 全部通过（`test_release_assets.py` `23/23`） |
| `tests/usb-host/run.py` / `server_counters_test.py` | 全部通过 |
| `tests/tftp-policy` CTest / `tests/firmware-core` CTest | `1/1` 与 `1/1` 通过 |

## 实板验收（`36cec7d`）

### 1. 启动扫描与看门狗顺序

| 轮次 | W25Q01 / `syswatch` 启动 | `FlashDB` 与配置加载完成 | 间隔 | 日志摘要 |
| --- | --- | --- | --- | --- |
| `boot1_36cec7d.log` | `19:32:29` | `19:32:36` | `7 s`（> 5 s IWDG） | `reboot=294 rt=17357 ft=17335`，`production configuration loaded` |
| `boot2_36cec7d.log` | `19:32:49` | `19:32:56` | `7 s`（> 5 s IWDG） | `reboot=295 rt=17357 ft=17335`，`production configuration loaded` |
| `boot3_36cec7d.log` | `19:33:08` | `19:33:14` | `6 s`（> 5 s IWDG） | `reboot=296 rt=17357 ft=17335`，`production configuration loaded` |
| 物理冷启动 | `20:37:10` | `20:37:17` | `7 s`（> 5 s IWDG） | 单次 Qboot 跳转，`reboot=297 rt=17420 ft=17398`，无 KV 错误 / HardFault / RT_ASSERT / WDT 复位 |

### 2. Modbus TCP 与串口 `paras_shell.c` 持久化

- 基线：`ver=(1,10000,1,1,0,0)`，探测器 `0x0080`（42 regs）正常，`cfg0=(65,300,80,120,0,0,0,1,8)`。
- 非法请求保护：`FC03 0x0110 cnt=1` → `8303`；`FC16 0x0110 bright=101` → `9003`。
- `FC16` 写亮度 `8 → 9`：耗时 `37.6 ms`，立即读回与 `COM5` 显示 `9%`；`reboot` 后 `after_reboot_9=(65,300,80,120,0,0,0,1,9)`。
- 串口 `paras_shell.c`：`paras set bright 65543` → `Invalid key, value or parameter combination.`；`paras set bright 8` → `Configuration saved; live update posted.`、`bright->8%`，立即 `FC03` 读回 `8`；`reboot` 后 `Reboot:297`、`Bright:8%`、`after_reboot_8=(65,300,80,120,0,0,0,1,8)`。

### 3. 150 秒只读轮询

执行 `tests/modbus/board_poll.py 192.168.123.100`：

- `requests=1068 peak=0.0016s busy_recoveries=0`（退出码 `0`，无重启）。
- 窗口内 `Run: 12d01:17 -> 12d01:20`、`Flt: 12d00:55 -> 12d00:58`（确认 `pflash` 正常写入运行历史）。
- 轮询后 `cfg_post=(65,300,80,120,0,0,0,1,8)`。

### 4. Qt 桌面端（`Widetemp.exe`）联板

- 未读保护：`snapshot='尚未读取设备'`，`read_en=True`，`write_en=False`，`restore_en=False`。
- 在线状态与断开：`在线，数据有效`、`192.168.123.100`、`应用固件 10000`、`Bootloader 1.0.0`，运行时间 `212`（`13:08:22`）→ `214`（`13:08:26`）；点击断开后字段清空为 `—` / `未读取`。
- 整组配置读写：读取成功（`write_en=True`）；写 `9%` → `整组配置已保存并读回确认。` 且 `COM5` `Bright:9%`；写回 `8%` → `整组配置已保存并读回确认。` 且 `COM5` `Bright:8%`。
- 最终核对 `0x0300`：`diag=(1093, 5)`（5 次异常分别为 2 次主动非法请求 `8303`/`9003` 与 3 次测试脚本误探 `0x0000`/`0x000A` 的 `8302`，无非预期异常），`cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8)`。

### 5. 以太网 `e0` 拔插网线

- `READY wall=14:06:58.726 uptime=3727s cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8) diag=(1816, 5)`。
- `DROP wall=14:07:31.339 last_uptime=3757s TimeoutError`（`COM5`：`01-01 20:35:42 I/drv.emac: link down`）。
- `RECOVERED wall=14:08:15.998 downtime=44.66s uptime=3757->3805s restarted=False cfg_unchanged=True max_lat_before=0.76ms max_lat_after=0.52ms diag_after=(1947, 5)`（无新增异常）。

### 6. 物理断电约 5 秒

- `READY wall=14:08:25.921 uptime=3814s cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8)`。
- `DROP wall=14:08:45.582 last_uptime=3833s ConnectionResetError`（`COM5`：`01-01 20:36:58 I/drv.emac: link down`）。
- 冷启动日志：单次 `Jump to application running ...`、`sram init success`、`20:37:10` W25Q01/`syswatch` → `20:37:17` `FlashDB` / `reboot=297 rt=17420 ft=17398` / `production configuration loaded`。
- `RECOVERED wall=14:09:35.822 outage=50.24s uptime=3833->12s cold_reboot=True cfg_unchanged=True diag_after=(9, 1)`。

### 7. 堆、栈与最终板端状态

| 线程 | 优先级 | 栈大小 | 峰值占用（轮询前 / 轮询后） |
| --- | --- | --- | --- |
| `mbuptime` | 25 | 3072 B | `41%` / `41%` |
| `pflash` | 25 | 2560 B | `51%` / `51%` |
| `syswatch` | 0 | 1024 B | `48%` / `48%` |
| `Paras` | 23 | 1024 B | `14%` / `22%` |
| `tshell` | 20 | 4096 B | `14%` / `15%` |

- 堆统计：`sram` 总计 `1048576 B`（峰值 `26760`–`27072 B`，可用 `1021976`–`1022000 B`）；片内 `heap` 总计 `46440 B`（峰值 `38248 B`，可用 `10264`–`10952 B`，高于 `8192 B` 预留阈值）。
- 最终状态：`Reboot:298`、`Bright:8%`、`Run:12d02:20`、`Flt:12d01:58`、`sram` 可用 `1022000 B`、片内 `heap` 可用 `10264 B`、`cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8)`。

## 未测项、已取消项与历史版本索引

- **已取消**：示波器同步测量电源跌落、持续低压、外存先掉电下的 NRST、PVD 与输出状态（现场无示波器设备，经用户确认取消）。
- **未在 `36cec7d` 正式分区重测**：
  - 强制填满正式分区触发最深 GC 与 `pending-verification` 实板栈高水位（保护正式参数区寿命与数据，未注入破坏性满库写入；主机端已用 `widetemp_config_restart_full` 与 `test_full_1mib_missing_and_pending_reads` 覆盖）。
  - Windows 10 S3 休眠唤醒两轮仅在历史提交 `af26a52` 执行通过（同一 `Widetemp.exe`，SHA-256 `6e34fedb6dc224ef44de3dc9b9c54af0daf692a3fc121d44a67b35fae1781497`，`widetemp-desktop/` 未变）。
  - 实板注入 SPI 故障复测 `verify_pending` 下 `1000 ms` 冷却与 `storage_suspect` 恢复（已在主机 `tests/firmware-reliability/paras.c` 与 `config_flashdb_fault_test.c` 覆盖）。
- **历史提交（仅供对照，不作为当前 head 验收依据）**：
  - `520dbcbf655a9509524177caffde8697fdab2274`（历史 CI `51221046799`）
  - `af26a523e43acd94a1f49e882cc3d5ea54ed781c`（历史 CI `51225826507`，首次完成实板 + Qt + S3 休眠唤醒）
  - `5ab9d06efa9040e0d89a98444daf78f1e4dd1f37`（历史 CI `51234218413`，ZCode 初审 7979281207 对象）
