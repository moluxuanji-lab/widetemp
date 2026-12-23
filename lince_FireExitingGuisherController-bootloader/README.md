# Fire Controller Bootloader (`lince_FireExitingGuisherController-bootloader`)

## 简介

本目录包含 Widetemp 灭火控制器的 **Bootloader 固件**（基于 STM32F407ZET6 + RT-Thread + QBoot），运行地址为 `0x08000000`（`bl` 分区，128 KiB），负责校验并释放 `download` / `factory` 分区中的 QuickLZ 压缩 RBL 镜像至 `app` 分区（`0x08020000`，384 KiB），随后跳转运行应用固件。

> [!WARNING]
> **请勿随意执行 `pkgs --update`、`menuconfig` 保存或 `scons --target=mdk5`！**
>
> 本工程根目录的 `rtconfig.h`（包含 `QBOOT_PRODUCT_CODE` 与版本配置）为手工维护文件，且第三方目录中存在就地改动（见下方清单）。直接执行 `pkgs --update` 会覆盖 `_latest` 软件包，执行 `menuconfig` 保存会重写 `rtconfig.h`，可能导致产品码、版本信息或分区表丢失。

## 定制改动清单

### 位于 `applications/` 的定制代码

- `applications/boot_ota_policy.c` / `applications/boot_ota_policy.h`：Bootloader 端纯 C11 OTA 策略与校验模块（IEEE CRC-32、QuickLZ 无加密 RBL 头校验、`part_name == "app"` 与 `raw_size <= app_part->len - 96` 边界校验、`align8(file_size) + 4` 擦除长度计算、`download` 分区释放前审计、`.rbl` 确定性文件名选择与 `.done` 路径格式化），支持主机端单元测试。
- `applications/app_ota.c`：外置 NOR (`W25Q01`) 不可用时跳过 OTA 并调用 `jump_to_app_or_reset()`；USB 挂载同时兼容 `ud0-0` 与 `udisk0` 并校验挂载点设备归属（含启动重试与超时日志）；按字典序依次尝试 `.rbl` 候选（被拒候选跳过且不修改文件，达到 16 候选上限输出告警）；擦写 `download` 前完成完整 RBL 头 + 载荷 CRC-32 校验，失败清理擦除检查返回值并重试一次；擦除长度覆盖 QBoot 释放标记；成功后重命名为 `.done` 防止重复刷写；退出前以失败关闭（fail-closed）策略审计 `download` 分区头部，读/擦除均重试 3 次，无法清除非法镜像时调用 `jump_to_app_or_reset()`（若 `qbt_jump_to_app()` 因应用向量无效返回，则延时 3000 ms 并执行 `rt_hw_cpu_reset()` 及兜底死循环），确保 `qboot.c:1237` 释放路径不可达。
- `applications/boot_image_check.c` / `applications/boot_image_check.h`：项目自有 RBL 完整校验模块，复用 QBoot 已链接的公开 QuickLZ 解压接口逐块校验 `pkg_crc`、压缩块布局、解压后 `raw_size`/`raw_crc`，并识别解压镜像中的 `WIDETEMP_BOOT_CONFIRM_V1` 确认能力标记；不修改 QBoot 源码。
- `applications/boot_state.c` / `applications/boot_state.h`：在 `system` 分区前两个 4 KB 槽保存启动确认/试运行/恢复出厂状态（布局见仓库根 `shared/boot_state.h`）。在 QBoot 释放 `download` 前处理待恢复请求和 3 次试运行失败后的自动回滚：完整校验并复制 `factory` 分区 RBL 到 `download`；3/3 回滚前检查新上传的合法待释放镜像并在 factory 与失败镜像相同时打断循环；USB 扫描后识别尚未释放的合法 `download` 镜像并开始试运行。旧镜像（无确认标记）不进入试运行计数，旧 factory 恢复后直接置为已确认。应用侧 `applications/boot_state.c` 在启动运行满 10 秒后写入确认。Bootloader 版本由项目手工维护的根目录 `rtconfig.h` 中 `QBOOT_PRODUCT_VER` 标识（当前 `v1.1.0 2026.12.24`，应用要求 >= v1.1.0）。

### 第三方目录就地改动清单

| 文件路径 | 定制说明 |
| --- | --- |
| `packages/qboot-latest/src/qboot.c` | 保留 `widetemp_boot_version` 锚点供应用读取实际 Bootloader 版本 |
| `rt-thread/components/fal/samples/porting/fal_cfg.h` | STM32F407 片内 Flash + W25Q01 外置 Flash 的 FAL 分区表（须与应用工程完全一致） |
| `rt-thread/components/fal/samples/porting/fal_flash_sfud_port.c` | `init()` 检查 `sfud_dev == NULL \|\| !sfud_dev->init_ok` 并返回 `-1`；`read()`/`write()`/`erase()` 在设备缺失/未初始化以及 `sfud_read()`/`sfud_write()`/`sfud_erase()` 返回非 `SFUD_SUCCESS` 时返回 `-1`，避免 `assert()` 死循环 |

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
