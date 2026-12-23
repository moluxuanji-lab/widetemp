# Fire Controller Application Firmware (`lince_FireExitingGuisherController`)

## 简介

本目录包含 Widetemp 灭火控制器的 **应用固件**（基于 STM32F407ZET6 + RT-Thread + QP/C），运行地址为 `0x08020000`（`app` 分区，384 KiB），由 `lince_FireExitingGuisherController-bootloader`（QBoot）引导启动。

> [!WARNING]
> **请勿随意执行 `pkgs --update`、`menuconfig` 保存或 `scons --target=mdk5`！**
>
> 本工程根目录的 `rtconfig.h` 为手工维护配置，且部分第三方目录中仍保留少量就地定制改动（见下方清单）。直接执行 `pkgs --update` 会将 `_latest` 软件包覆盖回上游版本，执行 `menuconfig` 保存会重写 `rtconfig.h`，执行 `scons --target=mdk5` 可能会丢失工程手工配置。如需升级软件包或调整内核配置，必须先核对下方清单并在合并后重新通过全量编译与实板验收。

## 目录说明与定制改动清单

### 已迁移至 `applications/` 的定制代码

- **TFTP 服务与 OTA 搬运**（原在 `packages/netutils-latest/tftp/tftp_port.c`）：
  - `applications/tftp_service.c`：使用强符号覆盖 `tftp_file_open/read/write/close`，仅对 `tftps` 服务线程作用域启用每会话独立句柄、并发虚拟文件 `/log/index.txt`、低优先级 `tftps`（优先级 27）、写入并发互斥、残包清理以及擦写 Flash 前的完整 QBoot RBL 校验。
  - `applications/tftp_policy.c` / `applications/tftp_policy.h`：写权限白名单（仅允许 `/download/<name>.rbl` 与 `/factory/<name>.rbl`）、写传输完整性跟踪与 QuickLZ RBL 头校验纯逻辑（支持主机端单元测试）。
  - `applications/config.h`：集中定义 `TFTP_SERVER_*`、`TFTP_FW_COPY_*` 及 `TFTP_RBL_PRODUCT_CODE` 配置宏。
  - `packages/netutils-latest/tftp/tftp_port.c` 已恢复为最小 `RT_WEAK` 默认实现。

- **可主机测试的纯 C 核心逻辑模块**（`applications/`）：
  - `applications/fire_alarm_eval.c` / `applications/fire_alarm_eval.h`：探测器与 BMS 温度火警判定、确认与单样本解除逻辑。
  - `applications/fire_logic.c` / `applications/fire_logic.h`：灭火状态目标选择、气瓶优先级与空瓶防复用、有/无命令故障判定及复检时机逻辑。
  - `applications/status_logic.c` / `applications/status_logic.h`：系统总故障判定（含 `bms_checksumErr` 与屏蔽）及 Modbus `0x0040`/`0x0041` 快照打包。
  - `applications/bms_codec.c` / `applications/bms_codec.h`：BMS 帧校验与上传帧位域编码（含 `SW_BASELINE_VER`）。
  - `applications/boot_state.c` / `applications/boot_state.h`：应用启动自确认（运行满 `OTA_CONFIRM_DELAY_MS` 后在失败时按 5 秒间隔重试，写入共享启动状态）、恢复出厂请求与旧 Bootloader 陈旧请求清理；镜像内嵌 `WIDETEMP_BOOT_CONFIRM_V1` 确认能力标记；`0x0311` 仅在已安装 Bootloader >= v1.1.0 时报告能力。共享记录布局与最低版本常量见仓库根 `shared/boot_state.h`。
  - `applications/modbus_factory_restore.h`：维护口 `0x0311` 恢复出厂固件命令的纯协议处理（主机可测，支持按 Bootloader 能力门控）。
  - 注意：应用自确认、自动回滚与恢复出厂要求应用与 Bootloader 同步升级；仅更新应用时 Bootloader 仍为旧版，不提供回滚保护，`0x0311` 返回异常 `02`。

### 仍保留在第三方目录的就地改动清单

| 文件路径 | 定制说明 |
| --- | --- |
| `rt-thread/components/utilities/ulog/backend/file_be.c` | ulog 双文件后端（`sys` / `data` 分流至 `/log/`、轮转参数、专用 `"Data"` 标签过滤及弱符号 `ulog_formater()` 覆盖以输出无头 CSV，并按 `newline` 参数安全追加换行避免双换行） |
| `rt-thread/components/utilities/ulog/backend/console_be.c` | ulog 控制台输出过滤定制（排除专用 `"Data"` 标签，恢复 `LOG_RAW` 控制台输出） |
| `rt-thread/components/fal/samples/porting/fal_cfg.h` | STM32F407 片内 Flash + W25Q01 外置 Flash 的 FAL 分区表（`bl`、`app`、`paras`、`download`、`factory`、`system`、`filesystem`） |
| `rt-thread/components/fal/samples/porting/fal_flash_sfud_port.c` | `init()` 检查 `sfud_dev == NULL \|\| !sfud_dev->init_ok` 并返回 `-1`；`read()`/`write()`/`erase()` 在设备缺失/未初始化以及 `sfud_read()`/`sfud_write()`/`sfud_erase()` 返回非 `SFUD_SUCCESS` 时返回 `-1`，避免 `assert()` 死循环；保留 `rt_hw_app_vector_reconfig()` 重定向中断向量表 |
| `packages/qpc-latest/ports/rt-thread/qf_port.h` | QP/C 移植层临界区改为开关中断（`rt_hw_interrupt_disable`/`enable`），补 `NOTE3` 说明，并添加 `#ifdef Q_NASSERT` 编译期 `#error` 守卫 |
| `packages/qpc-latest/ports/rt-thread/qf_port.c` | `QActive_post_()`/`QActive_postLIFO_()` 中将 `rt_mb_send`/`rt_mb_urgent` 移入临界区消除 `nFree`/`refCtr` 竞态，满队列分支使用 `Q_ERROR_CRIT_(510)` |
| `packages/qpc-latest/ports/rt-thread/qf_hooks.c` | `Q_onAssert()` 增加防重入保护，无条件先经 `rt_kprintf` 输出断言位置，非重入且线程调度可用上下文再经 ulog 落盘，落盘后锁调度再进入断言死循环以确保看门狗按预期复位 |

### 工程根目录手工维护配置

- `rtconfig.h`：手工维护的 RT-Thread 内核、组件与软件包功能宏配置（`menuconfig` 保存会直接重写该文件）。

> **说明**：禁止直接修改 `rt-thread`、`qboot`、`qpc` 核心源码；新增业务定制代码应优先放在 `applications/` 或 `board/` 中。

## 构建说明

### 外扩 SRAM 低压复位

STM32F407ZE 应用在使用外扩 SRAM 时默认启用 `BSP_SRAM_PVD_RESET`。初始化外存前启用 PVD 级别 6，低压时通过 EXTI16 请求系统复位。短时压降可能中断写入，持续低压可能导致反复进入 Qboot。此选项不修改 Bootloader 或 BOR 选项字节。

做关闭对照时，在应用 `.config` 中显式设为 `# CONFIG_BSP_SRAM_PVD_RESET is not set`，同时删除手工维护的 `rtconfig.h` 中对应的宏定义。重新构建后运行 `python ../tests/firmware-reliability/check_pvd.py --disabled`。默认构建运行同一命令时省略 `--disabled`。详见[台架验证及现场使用限制](../docs/pr25-board-validation.md)。

### GCC（SCons，与 GitHub Actions CI 一致）

在安装 `arm-none-eabi-gcc` 和 `scons==4.8.1` 的环境下，于本目录执行：

```bash
RTT_CC=gcc RTT_BUILD=release scons -j
```

构建产物位于本目录：`rtthread.bin`、`rt-thread.elf`（OTA 包通过仓库根目录 `.github/scripts/package-ota.py` 生成 QuickLZ 压缩的 `.rbl`）。

### Keil MDK5

直接打开 `project.uvprojx` 编译。新增 `applications/*.c` 文件时需同步更新 `project.uvprojx`（SCons 会通过 `applications/SConscript` 自动收录）。

## 调试与下载

- 串口调试终端：`UART1`，`115200 8N1`。
- 烧录地址：应用固件位于 `0x08020000`（Bootloader 位于 `0x08000000`，日常仅更新应用固件时请勿擦写 Bootloader 区域）。
- TFTP 服务：监听维护口 `69/UDP`，仅允许向 `/download/<name>.rbl`（升级并重启）与 `/factory/<name>.rbl`（更新出厂区，不重启）写入合法 QuickLZ 无加密 RBL 包（校验产品识别码与 CRC-32），其余路径只读。

- CAN 帧格式与畸形帧丢弃日志说明见 [docs/can-frame-formats.md](../docs/can-frame-formats.md)。
