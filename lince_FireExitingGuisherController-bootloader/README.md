# Fire Controller Bootloader (`lince_FireExitingGuisherController-bootloader`)

## 简介

本目录包含 Widetemp 灭火控制器的 **Bootloader 固件**（基于 STM32F407ZET6 + RT-Thread + QBoot），运行地址为 `0x08000000`（`bl` 分区，128 KiB），负责校验并释放 `download` / `factory` 分区中的 QuickLZ 压缩 RBL 镜像至 `app` 分区（`0x08020000`，384 KiB），随后跳转运行应用固件。

> [!WARNING]
> **请勿随意执行 `pkgs --update`、`menuconfig` 保存或 `scons --target=mdk5`！**
>
> 本工程根目录的 `rtconfig.h`（包含 `QBOOT_PRODUCT_CODE` 与版本配置）为手工维护文件，且第三方目录中存在就地改动（见下方清单）。直接执行 `pkgs --update` 会覆盖 `_latest` 软件包，执行 `menuconfig` 保存会重写 `rtconfig.h`，可能导致产品码、版本信息或分区表丢失。

## 定制改动清单

### 第三方目录就地改动清单

| 文件路径 | 定制说明 |
| --- | --- |
| `packages/qboot-latest/src/qboot.c` | 保留 `widetemp_boot_version` 锚点供应用读取实际 Bootloader 版本 |
| `rt-thread/components/fal/samples/porting/fal_cfg.h` | STM32F407 片内 Flash + W25Q01 外置 Flash 的 FAL 分区表（须与应用工程完全一致） |

### 工程根目录手工维护配置

- `rtconfig.h`：手工维护的 QBoot 配置（含 `QBOOT_PRODUCT_CODE`、QuickLZ `QLZ_COMPRESSION_LEVEL 3` 与产品版本宏）。

> **说明**：分区表改动必须同时保持应用工程与 Bootloader 工程的 `fal_cfg.h` 完全一致。

## 构建说明

### GCC（SCons，与 GitHub Actions CI 一致）

在安装 `arm-none-eabi-gcc` 和 `scons==4.8.1` 的环境下，于本目录执行：

```bash
RTT_CC=gcc RTT_BUILD=release scons -j
```

构建产物位于本目录：`rtthread.bin`、`rt-thread.elf`。

### Keil MDK5

直接打开 `project.uvprojx` 编译。

## 调试与下载

- 串口调试终端：`UART1`，`115200 8N1`。
- 烧录地址：`0x08000000`（仅在明确需要更新 Bootloader 时刷写，日常应用验证不应修改 Bootloader 分区）。
