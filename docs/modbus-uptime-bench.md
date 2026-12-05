# STM32F407 ↔ Qt Modbus TCP 只读运行时间联调

此功能只用于隔离台架。上位机地址固定为 `192.168.123.100:502`；
Modbus 请求使用 Unit ID 1、功能码 `0x03`、零基起始地址 `0x0042`、数量 2。
寄存器 `0x0042/0x0043` 以高字在前组成无符号 32 位运行秒数。
写请求也不被接受。不新增身份校验、配置落盘或控制命令。

## 只读诊断寄存器

| 零基地址 | 含义 |
| --- | --- |
| `0x0040` | 最近一次 CCU 状态快照。位 15 表示已有快照；位 0/1 为一级/二级报警，位 2 为 CCU 现有阀门状态。 |
| `0x0041` | 最近一次 CCU 故障快照。位 15 表示已有快照；位 0 到 8 分别为总线开路、BMS 通信超时、压力、动作、反馈、CCU 离线、发送、接收、校验故障。 |
| `0x0042–0x0043` | 无符号 32 位应用运行秒数，高字在前，原有读取方式不变。 |
| `0x0044` | 当前启动原因。0 为未知；1 至 7 分别为欠压、复位引脚、上电、软件、独立/窗口看门狗、低功耗复位。 |
| `0x0045` | 应用 BSP 入口观察到的 `(RCC_CSR >> 24) & 0xFE` 原始标志。位 1 到 7 分别为 BOR/PIN/POR/SFT/IWDG/WWDG/LPWR。0 表示未观察到标志，不代表没有发生复位。 |

FC03 支持按两寄存器为一组读取，或从 `0x0040` 一次读六个寄存器。
CCU 快照来自既有发送周期，不等于当前传感器已就绪；未生成快照时位 15 为 0。
新版 QBoot 跳转前保持 RCC 时钟反初始化，但不清复位标志。应用在 HAL 初始化前
读取原始标志，之后清一次作为下次启动的基线。首升、旧 Bootloader 提前清除或
未能进入应用的多次启动会影响证据。没有标志或多个不兼容标志时一律显示未知，
不把业务复位事件当 MCU 重启。此改动需配套验证新版 Bootloader 与应用。

Qt 先尝试读六个寄存器；旧版固件返回非法地址时，本次连接改为只轮询原有
运行时间，并提示诊断不受支持。超时或断开时清空所有读数。

## 构建与无板联调

1. 在应用固件目录 `lince_FireExitingGuisherController` 使用项目原有的
   RT-Thread Env / ARM GCC 构建环境，先运行 `scons -c`，再显式运行
   `scons modbus_bench=1`。该配置只把 STM32 原生以太网 `e0` 设置成
   `192.168.123.100/24`（无网关），不改 W5500 配置及控制逻辑。
   默认构建不启用 Modbus 监听，原生以太网地址仍为 `192.168.62.100`；
   官方发布流程不启用台架配置。**不要将台架固件用于现场。**
2. 正常构建 Qt 上位机。需要回环测试时用已安装 Qt Test 的环境配置：

   ```sh
   cmake -S 20260201_czxmhxt -B build/modbus -DWIDETEMP_BUILD_MODBUS_TESTS=ON
   cmake --build build/modbus
   ctest --test-dir build/modbus --output-on-failure -C Debug
   ```

   单配置生成器也可运行上面的 CTest 命令；多配置生成器需以对应配置构建。
   回环服务复用固件的协议应答器，测试分段收包、读取递增值、读超时、
   断线和交易号不匹配。它不模拟 STM32 网卡或整个 RT-Thread 系统。

## 实板验收（合并前必须提供真实结果）

1. 只使用隔离台架，断开执行器和真实灭火输出。按照项目已有烧录流程仅更新应用
   固件，不改 Bootloader。把电脑接到板上原生 Ethernet 接口（`e0`，不是
   W5500），电脑网卡使用未冲突的 `192.168.123.10/24`，不设置网关。
2. 在 Qt 的「Modbus 运行时间」页点「连接」，间隔数秒观察两次读数；
   运行秒数应递增。这是读取实际板卡数据的验收，不以 TCP 连上代替。
3. 拔掉网线或停止板端响应，应显示断开/读取超时，运行时间不再作为实时值显示。
   恢复网线后手动重新连接，应恢复有效读数。
4. 在 PR 记录当前提交 SHA、板卡、应用固件与 Qt 版本、实际读数和断线结果；
   附日志或截图。未测、失败或证据不对应当前提交，不得合并。

### Startup reason provenance

Hardware reset flags are captured before clearing the hardware latch and remain
available as the current boot's report. QBoot consumes a one-shot software
restart source from the STM32F407 backup domain (BKP18R/BKP19R) on entry and
hands it off to the app using a distinct stage tag. The app consumes that
handoff at startup. A reset during QBoot or a failed handoff must not label a
later reset with the previous request. These scratch registers are separate
from the RTC calendar backup registers and are not used as an event log.

The existing long-press button and CCU reset command still log and reset as
before. Cause 8 identifies the button, 9 the separate host restart backend
when present, and 10 the existing CCU reset command. A software reset without
a valid matching source remains software reset. No host restart command is
added by this change. The independent raw RCC flags remain reported.
