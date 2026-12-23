# PR #28 实板验证记录

2026-12-23，STM32F407ZE 控制板，RT-Thread 5.1.0，上位机为 `Microsoft Windows 10 专业版 10.0.19045`（64 位）。测试使用 J-Link、COM5（115200）和维护以太网 `e0`（`192.168.123.100:502` ↔ PC `192.168.123.11/24`）。

**结论**　在 PR #28 提交 [af26a52](https://github.com/moluxuanji-lab/widetemp/commit/af26a523e43acd94a1f49e882cc3d5ea54ed781c) 上完成离线回归、双编译器构建（ARM GCC 10.3.1 与 Keil `armclang` V6.24）、仅烧录应用区（`0x08020000`）后的实板启动/看门狗顺序、Modbus 与串口 `paras` 持久化、150 秒只读轮询、以太网 `e0` 拔插网线、物理断电 5 秒、Qt 桌面端联板以及 Windows 10 S3 休眠唤醒两轮验收。未修改 Bootloader，未在正式参数分区执行 `paras reset`，板卡原始配置 `(65, 300, 80, 120, 0, 0, 0, 1, 8)` 保持不变。

## 版本与可复核范围

| 项 | 值 / 说明 |
| --- | --- |
| 目标提交 | `af26a523e43acd94a1f49e882cc3d5ea54ed781c`（分支 `review28` → `origin/fix/modbus-confirm-saved-config`） |
| 改动范围 | `config_store_flashdb.c`、`tests/modbus/config-shadow/CMakeLists.txt`、`tests/modbus/config-shadow/config_flashdb_test.c`（3 个文件，`+274 / -7`，无第三方目录改动） |
| ARM GCC 10.3.1 | `tools/dev.py app`；ROM `351960 B / 384 KB`（`89.51%`），RAM `84624 B / 128 KB`（`64.56%`） |
| `rt-thread.elf` | `3562816 B`，SHA-256 `d085f9e3c9cdd47d03091b39dd776a5ca373d454e59482a79abaae387cb1d236` |
| `rtthread.bin` | `355480 B`，SHA-256 `54fa2942a95421258e357c883bf71de5efb7fef2f41fdd2c7e7ee135694b2937` |
| Keil `armclang` V6.24 | `tools/dev.py app-keil-build`；`0 Error(s), 0 Warning(s)`；`rt-thread.map` 确认 `config_store_flashdb.o(.text.$Sub$$_fdb_write_status)` 引用 `$Super$$_fdb_write_status`、`_fdb_flash_read` 与 `_fdb_get_status` |
| 桌面端 `Widetemp.exe` | `build/desktop23/Widetemp.exe`，SHA-256 `6e34fedb6dc224ef44de3dc9b9c54af0daf692a3fc121d44a67b35fae1781497`（`widetemp-desktop/` 自 `76ae350` 起未变更） |
| 烧录校验 | `tools/probe.py download application` 写入 `0x08020000`（`355480 B`），`VerifyBin` 返回 `Verify successful.`；因增量编译复用 `kservice.c`，串口 `version` 仍显示 `5.1.0 build Dec 22 2026 16:37:38`，镜像内容以 `VerifyBin` 为准 |
| 与主分支兼容性 | `git merge-tree --write-tree HEAD origin/main` 相对于 `origin/main`（`717834c`）无冲突 |

PVD 与镜像配对检查：

- `check_pvd.py`：`PVD_IRQHandler T, vector 0x0802bead`
- `attach.py pair application rt-thread.elf rtthread.bin`：通过
- `arm-none-eabi-nm` 确认 `__wrap__fdb_write_status` 已链接（并在最终烧录前包含 `!db` 空指针保护）

## 离线回归

| 测试集 | 结果 |
| --- | --- |
| `config-shadow` CTest（MinGW GCC 15.1.0 + Ninja） | `5/5` 通过（`10.05 s`）：`widetemp_config_shadow`、`widetemp_config_flashdb`、`widetemp_config_flashdb_faults`、`widetemp_config_flashdb_commit`（28 组 A/B 槽用例）、`widetemp_config_restart`（`seed=0/2/3/197/262`，183 次中断保存） |
| `widetemp_config_flashdb_faults` 关键输出 | `startup scan ff-header passed: oldest_changes=1 final_brightness=69`；`missing slots reads: single_miss=146 prod_missing=292 bench_missing=146 cached=10` |
| 1 MiB（256 扇区）GC 重启重放 | `restart_test.py widetemp_config_restart_test.exe --full` 通过：`seed=186 slot=0 operations=59 commit=58 erases=1 torn_prefixes=27`，`PASS 86 interrupted saves` |
| `python -W error tools/test_dev_tasks.py -v` | 通过 |
| `python -W error tools/test_dev_guards.py -v` | 通过 |
| `python -W error tools/test_release_assets.py -v` | 通过 |
| `python -W error tests/usb-host/run.py` | 通过 |
| `python -W error tests/firmware-reliability/run.py` | 通过（`storage`、`pvd`、`paras`、`can`） |
| `python tests/modbus/server_counters_test.py` | 通过 |
| `tests/tftp-policy` CTest | `1/1` 通过 |
| `tests/firmware-core` CTest | `1/1` 通过 |

代码变更摘要：

- 启动扫描期间，`__wrap__fdb_write_status` 仅在 `((fdb_kvdb_t)db)->in_recovery_check && kv_status_is_pre_write(db, addr)` 时放行 `FDB_KV_ERR_HDR` 写入（两次独立读状态字节到 `0xa5`/`0x5a` 预填缓冲，均须 `FDB_NO_ERR` 且一致为 `FDB_KV_PRE_WRITE`），否则返回 `FDB_WRITE_ERR`；保留 `FDB_KV_PRE_DELETE` 缓存失效与 `CONFIG_PRE_DELETE_FAILED` 返回。
- 缺槽时 `scan_uncached_slots()` 在 DB 锁内若两槽均不在 `kv_cache_table`，通过单次 `fdb_kv_iterate` 定位两槽并在 `found_mask == 3u` 时提前结束；任一槽已在缓存则回退 `fdb_kv_get_obj`；`write_slot()` 清除扫描掩码；`config_store_flashdb_load_state()` 保留独立的 `production_keys_absent()` 交叉核对。

## 实板验收

### 1. 启动扫描与看门狗顺序

初始化顺序为 `INIT_BOARD_EXPORT`（`rt_wdt_init`，`is_start=0`）→ `INIT_COMPONENT_EXPORT`（`rt_hw_spi_flash_init`、`syswatch_init`，优先级 0，启动 5 s IWDG）→ `INIT_ENV_EXPORT`（`db_paras_init`，`main` 线程优先级 10）。SPI/SFUD/FlashDB 初始化期间不关中断、不锁调度器，DMA 等待 `rt_completion_wait`，`bounded_wr` 调用 `rt_thread_delay(1)`，`syswatch` 可正常抢占喂狗。

| 轮次 | W25Q01 / `syswatch` 启动 | `FlashDB` 与配置加载完成 | 间隔 | 日志摘要 |
| --- | --- | --- | --- | --- |
| `boot2.log` | `16:47:39` | `16:47:45` | `6 s`（> 5 s IWDG） | `reboot=290 rt=17210 ft=17188`，`sp=300 tw=80 ta=120 dmsk=0 bmsk=0`，`production configuration loaded` |
| `boot3.log` | `16:48:20` | `16:48:26` | `6 s`（> 5 s IWDG） | `reboot=291 rt=17210 ft=17188`，`production configuration loaded` |
| 物理冷启动 | `16:59:09` | `16:59:16` | `7 s`（> 5 s IWDG） | 单次 Qboot 跳转，`reboot=292 rt=17220 ft=17198`，无 KV 错误 / HardFault / RT_ASSERT / WDT 复位 |

### 2. Modbus TCP 与串口 `paras` 持久化

- 基线：`ver=(1, 10000, 1, 1, 0, 0)`，`up1=40 -> up2=44`，探测器 `0x0080`（42 regs）正常，`cfg0=(65, 300, 80, 120, 0, 0, 0, 1, 8)`，`diag0=(14, 0)`。
- 非法请求保护：`FC03 0x0110 cnt=1` → `8303`；`FC16 0x0110 bright=101` → `9003`；`diag1=(17, 2)`，配置未变。
- `FC16` 写亮度 `8 → 9`：耗时 `37.1 ms`，立即 `FC03` 与 COM5 `paras` 均读回 `9%`；`reboot` 后 `Reboot:291`、`Bright:9%`、`cfg=(65, 300, 80, 120, 0, 0, 0, 1, 9)`。
- 串口 `paras set bright 65543` → `Invalid key, value or parameter combination.`；`paras set bright 8` → `Configuration saved; live update posted.`、`bright->8%`，立即 COM5 与 `FC03` 均读回 `8`；`reboot` 后 `Reboot:292`、`Bright:8%`、`Run:11d22:50`、`Flt:11d22:28`、`cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8)`。

### 3. 150 秒只读轮询

执行 `tests/modbus/board_poll.py 192.168.123.100`：

- `requests=1068 peak=0.0017s busy_recoveries=0`（退出码 `0`，无重启）。
- 窗口内 `Run: 11d22:50 -> 11d22:52`、`Flt: 11d22:28 -> 11d22:30`（确认 `pflash` 正常写入运行历史）。
- 轮询后 `diag=(1070, 0)`，`cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8)`。

### 4. 以太网 `e0` 拔插网线（脚本）

- `READY 10:25:54.703 uptime=409s diag=(1074, 0)`。
- `DROP 10:27:08.936 last_uptime=481s TimeoutError`（COM5：`I/drv.emac: link down`）。
- `RECOVERED 10:28:25.754 downtime=76.82s uptime=560->561s`，`restarted=False`，`cfg_unchanged=True`，`max_lat_before=0.79ms`，`max_lat_after=0.76ms`，`diag_after=(1371, 0)`。

### 5. 物理断电约 5 秒

- 断电前：`Reboot:292`、`Bright:8%`、`Run:11d23:00`、`Flt:11d22:38`、`uptime=622s`、片内堆可用 `10152 B`。
- `DROP 10:29:46.992 last_uptime=641s ConnectionResetError`（COM5：`I/drv.emac: link down`）。
- 上电后单次 Qboot 跳转，`sram init success`，`16:59:09` SFUD/`syswatch` → `16:59:16` FlashDB/`production configuration loaded`。
- `RECOVERED 10:31:04.837 outage=77.84s uptime=11->12s`，`cold_reboot=True`，`cfg_unchanged=True`，`diag_after=(9, 1)`（启动初期 1 次忙/异常后自动恢复）。
- 恢复后：`Reboot:293`、`Bright:8%`、`Run:11d23:00`、`Flt:11d22:38`、`sram` 可用 `1021904 B`、片内堆可用 `10368 B`。

### 6. Qt 桌面端（`Widetemp.exe`）联板

- 未读保护：`snapshot='尚未读取设备'`，`read_en=True`，`write_en=False`，`restore_en=False`。
- 在线状态与断开：显示 `在线，数据有效`、`192.168.123.100`、`应用固件 10000`、`Bootloader 1.0.0`、`板卡状态='未报告报警或开阀'`、`板卡故障='总线开路、BMS 通信故障'`，运行时间 `327`（`10:36:19`）→ `329`（`10:36:23`）；点击断开后全部字段清空为 `—` / `未读取`。
- 整组配置读写：读取成功（`已读取当前整组配置，尚未验证是否已保存。`，`BRIGHT_INITIAL='8'`，`write_en=True`）；写入 `9%` → `整组配置已保存并读回确认。` 且 COM5 读回 `Bright:9%`；写回 `8%` → `整组配置已保存并读回确认。` 且 COM5 读回 `Bright:8%`；`diag=(29, 1)`（相对联板前 `(10, 1)` 无新增异常），`cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8)`。
- 在线 `e0` 拔插网线：`READY_GUI 10:38:17.894 uptime=444` → `GUI_DROP 10:38:37.100`（`读取超时，数据失效，1 秒后重连`，`uptime='—'`，`board_status='—'`，`board_fault='—'`，`stale_cleared=True`，COM5：`I/drv.emac: link down`）→ `GUI_RECOVERED 10:39:27.521 downtime=50.42s uptime=460->513->515 restarted=False advancing=True`。

### 7. Windows 10 S3 休眠唤醒

使用 `Power-Troubleshooter` Event ID 1 核对休眠与唤醒时间：

- **第 1 轮（连接中休眠）**：`READY_SLEEP1 10:49:03.360 uptime=1089`；S3 休眠 `10:55:05.656` → 唤醒 `10:58:59.489`（`ResumeCount: 2`，`FullResume: 1430`，`gap=231.70s`，休眠前 `pre_uptime=1451`）；唤醒后 `10:58:59.527` 立即显示 `正在重连，数据失效` / `—` / `—` / `—`（`stale_shown_before_clear=False`，`saw_cleared=True`）→ `10:59:02.118` `连接超时，数据失效，2 秒后重连` → `10:59:04.107` 恢复 `在线，数据有效`，`uptime=1691->1693`。
- **第 2 轮（手动断开后休眠）**：`READY_SLEEP2 10:59:54.140`（断开前 `uptime=1740`，状态 `已断开` / `—`）；S3 休眠 `11:00:29.254` → 唤醒 `11:01:54.324`（`gap=82.56s`）；唤醒后连续观察 `15 s`，保持 `已断开` / `—`，`auto_reconnected=False`。

### 8. 堆、栈与最终板端状态

| 线程 | 优先级 | 栈大小 | 峰值占用 |
| --- | --- | --- | --- |
| `mbuptime` | 25 | 3072 B | `41%` |
| `pflash` | 25 | 2560 B | `51%`（启动后为 `52%`） |
| `syswatch` | 0 | 1024 B | `48%` |
| `Paras` | 23 | 1024 B | `22%`（启动后为 `14%`） |
| `tshell` | 20 | 4096 B | `14%` |

- 堆统计：`sram` 总计 `1048576 B`（峰值 `26760`–`27096 B`，可用 `1021904`–`1021976 B`）；片内 `heap` 总计 `46448 B`（峰值 `38248 B`，可用 `9912`–`10368 B`，高于 `8192 B` 预留阈值）。
- 最终状态：`Reboot:293`、`Bright:8%`、`Run:11d23:31`、`Flt:11d23:09`、`uptime=1891`、`sram` 可用 `1021976 B`、片内堆可用 `9912 B`、`cfg=(65, 300, 80, 120, 0, 0, 0, 1, 8)`。

## 未执行项与范围说明

- **已取消**：示波器同步测量电源跌落、持续低压、外存先掉电下的 NRST、PVD 与输出状态（现场无示波器设备，经用户确认取消）。
- **合并前待确认**：远端 GitHub Actions CI 对 `af26a523e43acd94a1f49e882cc3d5ea54ed781c`（及本文档提交）的运行结果尚未核查，合并 PR #28 前需确认全部必需检查通过。
- 本地台架原始日志索引：`boot1.log`、`boot2.log`、`boot3.log`、`e0_modbus.log`、`e0_serial.log`、`power_cycle_modbus.log`、`power_cycle_serial.log`、`qt_e0_serial.log` 及对应监控脚本均保留在本地验证目录，未提交二进制镜像。
