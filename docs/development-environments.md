# Windows 双机开发入口

在仓库根目录执行 `py -3 tools/dev.py doctor` 查看当前设备实际工具，再用 `py -3 tools/dev.py init` 生成本机工具路径映射。路径映射不进 Git，不修改系统 PATH，也不覆盖手工创建的 CMakeUserPresets.json。四套预设由仓库统一维护；旧版自动生成的两套重复预设在初始化时退役。

- **VS Code**：文件 → 打开文件夹 → 选整个 widetemp 仓库根目录。上位机、应用和 Boot 同窗出现，不需要专用工作区文件。运行任务可选上位机、固件应用或 Boot。F5 选择对应调试配置。上位机在 `widetemp-desktop/main.cpp` 的第一条可执行语句下断，Windows Qt 入口符号为 `qMain`；只看到 CRT 的 `main` 不代表源码调试通过。
- **VS Code 上位机两种操作路径**：运行和调试下拉有四条固定入口，分别为 Desktop (Qt): Debug / Release / RelWithDebInfo / MinSizeRel。每条 F5 仅构建与启动对应文件，不跟随 CMake Tools 当前选项。CMake Tools 中先运行一次 py -3 tools/dev.py deps 准备 MinGW/Qt/CMake/Ninja 与 libcurl，再通过 Configure Preset 选 MinGW Debug / Release / RelWithDebInfo / MinSizeRel；生成、运行、调试三个按钮跟随当前选中的预设，启动目标为 Widetemp。底栏扩展仍执行原有 Qt Debug 任务，不改变它的菜单。
- **上位机产物**：Debug 使用 build/vscode-desktop，Release / RelWithDebInfo / MinSizeRel 分别使用 build/desktop-release、build/desktop-relwithdebinfo、build/desktop-minsizerel。Debug 保留原来的构建目录。首次配置从本机映射选择 MinGW；已有 CMake 缓存不会只因工具路径有了别名而被视作换了编译器。仓库迁移后若旧缓存仍指向原目录，先移走对应的本地构建输出，再配置。四套按 CMake 原生优化与符号配置构建：Debug 有完整源码调试，RelWithDebInfo 带符号但优化会改变单步与变量可用性；Release 和 MinSizeRel 可以用调试器启动，不保证源码断点或变量。
- **Qt Creator**：先运行 `py -3 tools/dev.py deps`。打开 `widetemp-desktop/CMakeLists.txt`，选 `mingw-debug` 预设和与 Qt 匹配的 MinGW Desktop kit。构建目标 Widetemp；在 main.cpp 首条可执行语句打断点，然后从菜单“调试 → 开始调试”运行，并核对调用栈文件和行号。
- **Keil**：分别打开 `lince_FireExitingGuisherController/project.uvprojx` 和 `lince_FireExitingGuisherController-bootloader/project.uvprojx`，目标均为 rt-thread；应用使用 AC6，Boot 使用 AC5。Build/Rebuild 查看输出的错误与警告数；只有隔离且获准的目标才能进入实板调试，进入调试可能复位、下载或暂停目标。硬件页必须记录 probe 和实际源码断点；模拟器不等于实板。
- **编译与符号**：VS Code 的两个嵌入式预任务使用 `size-debug`（-Os + DWARF，避免 -O0 在受限分区内膨胀）。调试中某些变量可能因优化不可见。CI 保留原有 release 优化与产物，没有改变固件运行逻辑。Keil 的警告要单独注明，不用退出码 1 冒充错误或零警告。生成物和本机 paths 不进 Git。
- **GitHub**：`.github/workflows/build-release.yml` 在 main/PR 编译桌面、应用、Boot；既有版本标签触发真正的 Release 发布。验证时查 Actions 的 commit、三个 job 以及标签的 publish job 和附件。普通 main 上 publish 为 skipped 属于设计，不需为验证发新版本。
- **安装不在默认位置**：使用当前终端的 `WIDETEMP_QT_ROOT` 或 `WIDETEMP_QT_DIR`、`WIDETEMP_MINGW_BIN`、`WIDETEMP_CMAKE`、`WIDETEMP_NINJA`，以及 `WIDETEMP_RT_ENV`、`WIDETEMP_ARM_BIN`、`WIDETEMP_SCONS`、`WIDETEMP_JLINK`、`WIDETEMP_KEIL`、`WIDETEMP_SVD` 覆盖自动发现；ArmClang 可用 `WIDETEMP_ARMCLANG` 指定。再运行 init，检查 doctor 列出的安装。初始化不安装额外工具。

本机映射在被 Git 忽略的 .widetemp-tools 目录中，指向已经安装的工具。不要递归清理链接指向的安装目录。初始化不下载/擦除 MCU，也不发起调试。

VS Code 的上位机构建和 F5 会在缺少依赖时自动准备 libcurl；不需要另选准备任务。Qt Creator 从零配置时可用 `py -3 tools/dev.py deps`。应用与 Boot 的 GCC 任务分别把每次编译输出、退出码、ELF/BIN 哈希写入本机忽略的 `build/ide-logs/`，不会覆盖上次日志。独立设置 `WIDETEMP_QT_GDB`、`WIDETEMP_ARM_GDB` 只影响 doctor 的报告，实际 IDE 使用所选 MinGW / ARM 工具链随附的调试器。

日常使用“Firmware (GCC): Build”或“Bootloader (GCC): Build”做增量编译，无源码变化时提示 up to date 是正常结果。需要确认完整工具链时选择同一目标的“重新构建”：仅清理该工程已知 GCC 目标文件和 ELF/BIN、map、签名；不清理兄弟工程，不下载到板。

三个目标都有“编译 / 重新构建 / 清理”。“清理”只删除所选目标可再生的编译输出，不会运行编译器；Qt Debug 清理使用该构建的 Ninja 输出清单，不动 CMake 预设、用户配置和 libcurl 缓存。

应用和 Boot 两个工程均可从 VS Code 分别选 GCC 或 Keil 的编译/重新构建/清理。Keil 使用本项目的 `project.uvprojx` 调用 μVision（Build -b、Rebuild -r、Clean -c）；其 AXF 与 BIN 均在本工程 `build/keil/Obj/`，不再覆盖工程根的 GCC BIN。VS Code 的 Keil 任务不是原生 IDE 图形界面测试。

VS Code 的任务固定为 `<Target> (<Toolchain>): Build / Rebuild / Clean`：Desktop (Qt)、Firmware (GCC)、Firmware (Keil)、Bootloader (GCC)、Bootloader (Keil)。Build 增量；Rebuild 只重编所选目标；Clean 不编译。

### 实板调试：附加与下载分开

- VS Code 的两项“附加”不会下载程序，GDB Server 不在连接时复位或初始化寄存器；调试器仍会短暂停核。“下载并调试”是另一项明确写入操作。
- 原生 Keil 的应用与 Boot 均为 STM32F407ZE（512 KiB），不绑定具体探针。有多支探针时先在 Options for Target → Debug → Settings 确认设备。F7 只编译。原生 Keil 的 Ctrl+F5 默认不更新 Flash、不下载代码，只用 `LOAD %L INCREMENTAL NOCODE` 加载本工程 AXF 符号。要烧入已确认的映像，用 **Flash → Download**；只想看板上已有程序则不要点 Download，并先确认 AXF 确实对应它。
- **不下载不代表不影响运行**：驱动的 Connect / Reset after Connect 会决定是否复位；要求保留现场时先核对该选项，正常附加也可能短暂停核。不要用另一个构建的 AXF 显示出的源码行当作现场证据。Boot 入口若已经运行过去，只在允许复位的隔离台架上重现。

[Arm µVision LOAD：NOCODE、INCREMENTAL 与 %L](https://www.keil.com/support/man/docs/uv4/uv4_cm_load.asp)；[J-Link 的连接/复位选项](https://www.keil.com/support/man/docs/jlink/jlink_conf_debug.asp)。
