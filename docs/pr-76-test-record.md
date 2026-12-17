# PR #76 测试记录

2026-12-17，Windows 工作站。对应 [PR #76](https://github.com/moluxuanji-lab/widetemp/pull/76) 的代码提交 [ec99cec](https://github.com/moluxuanji-lab/widetemp/commit/ec99cec4844977b2e4f2ea55b82c7ad06841948d)。本记录汇总开发期间的构建测试、该提交的 CI 以及实板日志。

**结论**　四组镜像均通过下载校验、Attach 连接、Debug 读回比对和源码断点测试。旧应用与本地镜像不匹配时，Debug 按预期拒绝启动。Keil 应用在 `main` 以下的调用栈回溯仍有异常。

## 实板结果

隔离台架已断开执行器和真实灭火输出。目标为 STM32F407ZE，读得 Flash 容量 512 KiB。使用 J-Link V9、SEGGER 10.12、SWD 4 MHz、COM5 115200 和 Arm GDB 10.2.90。测试通过命令行执行任务脚本和 [launch.json](../.vscode/launch.json) 中的 GDB 指令，未覆盖 VS Code 图形界面交互。

| 工具链与目标 | BIN 字节数 | Download + VerifyBin | Attach 连接 | Debug 读回 | 硬件断点实际停靠位置 |
| --- | ---: | --- | --- | --- | --- |
| Keil AC6 6.24 应用 | 346800 | 通过 | 通过 | 一致 | `applications/main.c:16` · `0x0804AA5E` |
| Keil AC5 5.06u7 Bootloader | 119500 | 通过 | 通过 | 一致 | `applications/main.c:15` · `0x0800F73E` |
| GCC 10.3.1 size-debug 应用 | 348568 | 通过 | 通过 | 一致 | `applications/main.c:16` · `0x08026FF0` |
| GCC 10.3.1 size-debug Bootloader | 118072 | 通过 | 通过 | 一致 | `applications/main.c:15` · `0x08000F62` |

### 复测顺序和判据

1. 确认台架允许暂停、复位和写入。首次写入前已读取并校验原板 512 KiB Flash 备份，备份仅保留在工作站。
2. 先保留板上原应用，使用新构建、彼此匹配的 BIN 和 AXF 执行 Debug。实测输出 `application: chip Flash differs from local firmware. Debug refused.`，GDB 返回 1，未进入调试。此步骤验证了芯片比对能发现本地配对无法发现的差异。
3. 分别构建 Keil 与 GCC 产物，每轮按目标执行 Download。应用写入起点为 `0x08020000`，Bootloader 为 `0x08000000`。每次 J-Link 均报告 `Verify successful.` 后复位运行。
4. 分别执行 Attach 和 Debug。Attach 只校验本地文件并连接，GDB 返回 0；连接时 PC 可能在另一个分区，不能由此判断符号是否对应当前执行位置。Debug 暂停内核，按所选 BIN 长度读取 Flash，核对 SHA-256。
5. 为捕获启动阶段，读回成功后测试脚本额外执行 `monitor reset`、`hbreak applications/main.c:15`、`continue`，用 `info line *$pc` 记录实际行号，随后删除断点并恢复运行。日常 Debug 入口不会自动执行这次复位。
6. GCC 交叉测试后重新写入工作区的两份 Keil 镜像，均再次通过 VerifyBin。COM5 依次记录到 `Jump to application running ...`、`lwIP-2.1.2 initialized!`，发送 `version` 后收到 RT-Thread 5.1.0 和 shell 提示符。

### 实板读回 SHA-256

以下值对应本次调试构建。重新编译可能改变镜像，应使用同次构建的 BIN 和符号文件复核。

| 镜像 | SHA-256 |
| --- | --- |
| Keil 应用 | `142efd5327bc4a8dedb0c5a83751e9a2dd1417a504f4551163c5c38ae7b51c70` |
| Keil Bootloader | `ed087a58cb0abdf0209c7dd35b8eb0f024432069cf7f4ebd16d45694f00ebaf8` |
| GCC 应用 | `e1d144a84e0087ff5e4e29cdd7c3e22738de685d4ea7986cc4c78751bd78de80` |
| GCC Bootloader | `508e5feae5fd5f128f8b3a33a749ed2a2252306830a4811b55974282896ed759` |

## 构建与回归

| 检查 | 实测结果 |
| --- | --- |
| [GitHub Actions 50060441938](https://github.com/moluxuanji-lab/widetemp/actions/runs/50060441938) | 应用、Bootloader、Windows x64 全部通过。PR 未触发标签发布。 |
| `py -3 -W error -m unittest tools.test_dev_tasks tools.test_dev_guards` | 30 通过，1 项仅 Linux 执行的符号链接测试在 Windows 跳过。 |
| Keil Build / Rebuild / Clean | 两个工程无改动时编译 0 个文件，更新各自 main.c 时间戳后仅重编 1 个。全量重编应用 245 个、Bootloader 136 个。清理后两套 Keil 输出目录均无残留生成文件。 |
| `py -3 -u tools/release.py` | 临时源码副本无编译产物、工具映射或 dist，预置 curl 源码包。直接运行成功，两套目录各 9 个文件。另核验了 SHA-256 清单、HEX 地址和数据、符号配对、OTA CRC 与上位机 ZIP 完整性。 |
| 上位机与日志 | Debug、Release、MinSizeRel 构建通过。TFTP 下载测试 18 项、界面测试 7 项通过，覆盖工作目录与程序目录分离、取消传输、日志和设备文件路径。 |

## 评审注意事项

- Keil 应用全量重编 0 错误、0 警告，Bootloader 0 错误、98 条已有警告。
- GDB 加载 AXF 时提示 `Loadable section "RW_IRAM1" outside of ELF segments`。Keil 应用命中 `main` 后执行 `bt 3`，GDB 提示相邻栈帧相同并停止回溯。深层调用链未验证，现有输出不足以判定发生了栈损坏。
- Debug 会暂停内核，读回失败后也可能保持暂停。Download 会改写 Flash 并复位。日常操作见[开发环境说明](development-environments.md#实板调试附加与下载分开)。
