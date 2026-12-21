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

### 仍保留在第三方目录的就地改动清单

| 文件路径 | 定制说明 |
| --- | --- |
| `rt-thread/components/utilities/ulog/backend/file_be.c` | ulog 双文件后端（`sys` / `data` 分流至 `/log/` 及轮转参数） |
| `rt-thread/components/utilities/ulog/backend/console_be.c` | ulog 控制台输出过滤定制 |
| `rt-thread/components/fal/samples/porting/fal_cfg.h` | STM32F407 片内 Flash + W25Q01 外置 Flash 的 FAL 分区表（`bl`、`app`、`paras`、`download`、`factory`、`system`、`filesystem`） |
| `rt-thread/components/fal/samples/porting/fal_flash_sfud_port.c` | `init()`/`read()`/`write()`/`erase()` 在 SFUD 设备缺失或未初始化以及 `sfud_read()` 失败时返回 `-1`，避免 `assert()` 死循环；保留 `rt_hw_app_vector_reconfig()` 重定向中断向量表 |

### 工程根目录手工维护配置

- `rtconfig.h`：手工维护的 RT-Thread 内核、组件与软件包功能宏配置（`menuconfig` 保存会直接重写该文件）。

> **说明**：禁止直接修改 `rt-thread`、`qboot`、`qpc` 核心源码；新增业务定制代码应优先放在 `applications/` 或 `board/` 中。

## 构建说明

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
