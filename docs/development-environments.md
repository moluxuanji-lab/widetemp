# Windows 双机开发入口

在仓库根目录执行 `py -3 tools/dev.py doctor` 查看当前设备实际工具，再用 `py -3 tools/dev.py init` 生成本机工具路径映射。路径映射不进 Git，不修改系统 PATH，也不覆盖手工创建的 CMakeUserPresets.json。四套预设由仓库统一维护；只有当旧预设的 JSON 内容与按当前工具路径生成的旧版配置一致时，初始化才会停用这两套重复预设。工具移动或配置有改动时会保留原文件。

- **VS Code**：文件 → 打开文件夹 → 选整个 widetemp 仓库根目录。上位机、应用和 Boot 同窗出现，不需要专用工作区文件。按 `Ctrl+Shift+B` 或选择“终端 → 运行任务”，按目标和工具链选择 Build、Rebuild 或 Clean。例如，`Firmware (Keil): Build` 构建应用，`Bootloader (GCC): Build` 构建 Boot。F5 选择对应调试配置。上位机在 `widetemp-desktop/main.cpp` 的第一条可执行语句下断，Windows Qt 入口符号为 `qMain`；只看到 CRT 的 `main` 不代表源码调试通过。
- **VS Code 上位机两种操作路径**：运行和调试下拉有四条固定入口，分别为 Desktop (Qt): Debug / Release / RelWithDebInfo / MinSizeRel。每条 F5 仅构建与启动对应文件，不跟随 CMake Tools 当前选项。CMake Tools 中先安装 MinGW、Qt、CMake 和 Ninja，再运行一次 `py -3 tools/dev.py deps` 定位工具、创建本机别名并构建静态 libcurl，再通过 Configure Preset 选 MinGW Debug / Release / RelWithDebInfo / MinSizeRel；生成、运行、调试三个按钮跟随当前选中的预设，启动目标为 Widetemp。
- **上位机产物**：Debug 使用 build/vscode-desktop，Release / RelWithDebInfo / MinSizeRel 分别使用 build/desktop-release、build/desktop-relwithdebinfo、build/desktop-minsizerel。Debug 保留原来的构建目录。首次配置从本机映射选择 MinGW；已有 CMake 缓存不会只因工具路径有了别名而被视作换了编译器。仓库迁移后若旧缓存仍指向原目录，先移走对应的本地构建输出，再配置。四套按 CMake 原生优化与符号配置构建：Debug 有完整源码调试，RelWithDebInfo 带符号但优化会改变单步与变量可用性；Release 和 MinSizeRel 可以用调试器启动，不保证源码断点或变量。
- **Qt Creator**：先运行 `py -3 tools/dev.py deps`。打开 `widetemp-desktop/CMakeLists.txt`，选 `mingw-debug` 预设和与 Qt 匹配的 MinGW Desktop kit。构建目标 Widetemp；在 main.cpp 首条可执行语句打断点，然后从菜单“调试 → 开始调试”运行，并核对调用栈文件和行号。
- **Keil**：分别打开 `lince_FireExitingGuisherController/project.uvprojx` 和 `lince_FireExitingGuisherController-bootloader/project.uvprojx`，目标均为 rt-thread；应用使用 AC6，Boot 使用 AC5。Build/Rebuild 查看输出的错误与警告数；只有隔离且获准的目标才能进入实板调试，进入调试可能复位、下载或暂停目标。硬件页必须记录 probe 和实际源码断点；模拟器不等于实板。
- **编译与符号**：VS Code 的应用和 Bootloader GCC Build 使用 `size-debug`（-Os + DWARF）。调试中某些变量可能因优化不可见。CI 保留原有 release 优化与产物。Keil 的警告要单独注明。生成物和本机路径不进 Git。
- **GitHub**：PR 由 `.github/workflows/pr-check.yml`（`Pull Request CI`）触发，`main` 推送、`v*` 标签与手动触发由 `.github/workflows/build-release.yml`（`Build and release`）触发，两者共享只读复用工作流 `.github/workflows/ci-pipeline.yml`。共享流水线运行四个 CI job（`Firmware (application)`、`Firmware (bootloader)`、`Windows x64 desktop app`、`Verify release artifacts`）；`v*` 标签在全部通过后追加 `Publish GitHub Release` 发布 job。验证时查 Actions 的 commit、四个 CI job 以及标签的 publish job 和附件。普通 `main` 推送上发布 job 按设计跳过，不需为验证发新版本。
- **工具发现**。用当前终端的环境变量覆盖下表路径，运行 `py -3 tools/dev.py doctor` 查看结果。空值按未设置处理。具体工具的显式路径优先，失效时向标准错误输出变量名，该工具不再回退。doctor 仍可返回 0，请检查空字段和诊断。更正路径后运行 init，旧别名指向其他安装时先核对并移走对应的本机别名。init 不安装工具。

下表省略变量名前缀 `WIDETEMP_`。系统盘取自 `%SystemDrive%`，未设置时用 C 盘。Q 代表 `QT_ROOT` 指定的搜索根目录，默认在系统盘的 Qt 目录。它同时影响 Qt、MinGW、CMake 和 Ninja。根目录不存在会打印提示，独立指定的工具仍优先，CMake 和 Ninja 仍可从 PATH 发现。

| 变量 | 默认位置和判定条件（按查找顺序） |
| --- | --- |
| `QT_DIR` | `Q/6.12.0/mingw_64`，须含 `bin/Qt6Core.dll` |
| `MINGW_BIN` | `Q/Tools/mingw1510_64/bin`，须含 `g++.exe`，构建 curl 还需要 `gcc.exe` |
| `QT_GDB` | MinGW bin 下的 `gdb.exe` |
| `CMAKE`、`NINJA` | 分别查找 `Q/Tools/CMake_64/bin/cmake.exe`、`Q/Tools/Ninja/ninja.exe`，再查 PATH |
| `RT_ENV` | 系统盘根目录、用户主目录下的 `env-windows`，须含 `.venv/Scripts/scons.exe`。两处均未命中时也无法从 Env 推导 Arm GCC 路径 |
| `ARM_BIN`、`ARM_GDB` | Env 下的 `tools/gnu_gcc/arm_gcc/mingw/bin`，须含 `arm-none-eabi-gcc.exe`。GDB 默认取该 bin 下的 `arm-none-eabi-gdb.exe` |
| `SCONS` | Env 下的 `.venv/Scripts/scons.exe`，再查 PATH 中的 scons |
| `JLINK` | PATH 中的 `JLinkGDBServerCL.exe`，再依次查 `%ProgramFiles%` 和 `%ProgramFiles(x86)%` 下的 `SEGGER/JLink*/JLinkGDBServerCL.exe`，各自按目录名降序 |
| `KEIL`、`ARMCLANG` | 系统盘下的 `Keil_v5/UV4/UV4.exe`、`Keil_v5/ARM/ARMCLANG/bin/armclang.exe` |
| `SVD` | 系统盘下的 `Keil_v5/Packs/Keil/STM32F4xx_DFP/3.1.1/CMSIS/SVD/STM32F407.svd` |

本地 curl 构建优先使用 PowerShell 7，缺失时使用 Windows PowerShell。`build/curl/compiler.json` 记录 gcc.exe 路径、文件哈希和依赖脚本哈希。首次升级、记录不匹配、静态库、CMake 包配置或许可证文件缺失或为空时，deps 在新目录解压、配置、编译和安装，仅复用经 SHA-256 校验的源码包。成功后切换 install 并写入记录。旧安装保留在 `build/curl/previous-new-*`，确认不再需要后可移走。此检查不覆盖单独变更的 cc1、头文件或 CRT。遇到此类更新，请先移走 compiler.json 再运行 deps。

- **固件 GCC 代码提示**：升级后运行一次 `py -3 tools/dev.py init`。自定义安装时，将 `WIDETEMP_ARM_BIN` 指向完整工具链的 `bin` 目录。应用与 Bootloader 的 C/C++ 配置通过 `.widetemp-tools/armHome/bin` 启动 GCC，以便找到工具链内的 `cc1` 和系统头文件。GDB 继续使用 `armBin`。

本机映射在被 Git 忽略的 .widetemp-tools 目录中，指向已经安装的工具。不要递归清理链接指向的安装目录。初始化不下载/擦除 MCU，也不发起调试。

VS Code 的上位机构建和 F5 会在缺少依赖时自动准备 libcurl；不需要另选准备任务。Qt Creator 从零配置时可用 `py -3 tools/dev.py deps`。应用与 Boot 的 GCC 任务分别把每次编译输出、退出码、ELF/BIN 哈希写入本机忽略的 `build/ide-logs/`，不会覆盖上次日志。独立设置 `WIDETEMP_QT_GDB`、`WIDETEMP_ARM_GDB` 只影响 doctor 的报告，实际 IDE 使用所选 MinGW / ARM 工具链随附的调试器。

日常使用“Firmware (GCC): Build”或“Bootloader (GCC): Build”做增量编译，无源码变化时提示 up to date 是正常结果。需要确认完整工具链时选择同一目标的“重新构建”：仅清理该工程已知 GCC 目标文件和 ELF/BIN、map、SCons 签名库 `.sconsign.dblite`；不清理兄弟工程，不下载到板。

三个目标都有“编译 / 重新构建 / 清理”。“清理”只删除所选目标可再生的编译输出，不会运行编译器；Qt Debug 清理使用该构建的 Ninja 输出清单，不动 CMake 预设、用户配置和 libcurl 缓存。

在 VS Code 的“终端 → 运行任务”中选择 `Firmware (Keil)` 或 `Bootloader (Keil)`。Build 用 μVision `-b` 增量编译当前工程的 `project.uvprojx`。Rebuild 先清理该工程的 Keil 产物，再用 `-r` 全量重编。Clean 直接清理该工程 `build/keil/Obj/` 和 `build/keil/List/` 下已知的生成文件，包括交叉引用文件和构建日志，不调用 μVision。

构建结束后，终端显示完整编译输出、编译和汇编文件数以及产物路径。详细日志保存在仓库根目录的 `build/ide-logs/`。Keil 的 `rt-thread.axf` 和 `rtthread.bin` 保留在各工程的 `build/keil/Obj/`。VS Code 的 Keil Build 和 Rebuild 成功后还会将 AXF 和 BIN 复制到该工程根目录，即使本次无需重编源码。Keil Clean 逐个比对根目录副本，只删除与 Keil 输出内容一致的文件。

VS Code 的 GCC 和 Keil 任务共用工程根目录的 `rtthread.bin`，切换工具链会更新这个文件。直接打开 `project.uvprojx` 构建时请取 `build/keil/Obj/` 下的 BIN。根目录的 `rt-thread.elf` 是 GCC 符号文件，不能用于调试 Keil 镜像。

VS Code 的单目标任务采用 `<Target> (<Toolchain>): Build / Rebuild / Clean`。Build 增量编译，Rebuild 只重编所选目标，Clean 不编译。

### release

在 VS Code 按 `Ctrl+Shift+B` 选择 `release`，或在仓库根目录执行 `py -3 -u tools/release.py`。需要本机安装 Arm GCC、SCons、Keil、Qt MinGW、CMake 和 Ninja。首次准备 curl 时可能需要联网，已有匹配的编译器记录和完整安装缓存（含 `build/curl/install/LICENSE-libcurl.txt`）时可离线构建，无需保留 curl 源码归档。无需 GitHub、标签或推送。Windows 包默认要求 `ZLGCAN_SDK_ROOT` 指向经过校验的 x64 SDK；仅在明确构建不含 CAN 运行库的诊断包时设置 `WIDETEMP_ALLOW_MISSING_ZLGCAN=1`，工具会输出警告且归档不能直接使用 USB CAN。

每次均从当前工作区复制固件源码到临时目录，用 GCC 的 `RTT_BUILD=release` 和 Keil 的 `rt-thread` 目标分别全量构建应用和 Bootloader。上位机在独立目录全量构建一次 Release，打包 Qt、MinGW 运行库及 Qt 中文翻译（`translations/qtbase_zh_CN.qm`、`translations/qt_zh_CN.qm`）。构建不会替换当前工程根目录的调试文件。

成功后整体替换 `dist/gcc/` 和 `dist/keil/`，这两个目录中的旧文件会被删除。构建失败保留上一次成功的结果。每套包含应用和 Bootloader 的 BIN、HEX、符号文件（GCC 为 ELF，Keil 为 AXF）、`application.rbl`、`widetemp-windows-x64.zip` 和 `SHA256SUMS.txt`。OTA 版本由工具链名称和构建时间戳组成。交付上位机时解压整个 ZIP 到可写目录。

### 实板调试：附加与下载分开

应用和 Bootloader 各有三个 J-Link 入口。首次使用运行 `py -3 tools/dev.py init`。三个入口都使用所选工程根目录已有的 `rtthread.bin` 和匹配的 `rt-thread.elf` 或 `rt-thread.axf`，不会自动构建。需要新固件时先运行相应工具链的 Build。使用前确认目标板和探针，多支探针时只连接目标探针。

| 入口 | 位置 | 行为 |
| --- | --- | --- |
| Attach | 运行和调试，F5 | 只校验本地文件并加载符号。不主动下载、复位或暂停，也不读回 Flash 校验。 |
| Debug | 运行和调试，F5 | 暂停内核，在当前 GDB 连接上按 BIN 长度读回 Flash，从应用的 `0x08020000` 或 Bootloader 的 `0x08000000` 开始。SHA-256 不一致或读取失败时启动失败。不会自动烧写或运行到 main。 |
| Download | 终端 → 运行任务 | 使用 J-Link Commander 写入已匹配的 BIN，执行 `VerifyBin`，成功后复位运行。不启动调试会话。 |

启动前，`tools/attach.py select` 从工程根目录的 GCC `rt-thread.elf` 和 Keil `rt-thread.axf` 分别还原 Flash 镜像，与同目录的 `rtthread.bin` 比对 SHA-256。只有唯一匹配时才把该符号文件原样复制到 `build/attach/rt-thread.elf` 供 Cortex-Debug 加载。终端会显示选中的工具链和源文件路径。没有匹配或两者都匹配时停止，请检查同次构建的文件。可用 `py -3 tools/attach.py select application` 或 `py -3 tools/attach.py select bootloader` 离线验证。

需要更换固件再调试时，先执行 Download，再启动 Debug。Debug 会暂停设备，校验失败后也可能保持暂停。只在允许暂停或复位的隔离台架操作。必须保持运行时不要连接探针。Attach 只检查本机产物，重新编译后尚未烧录时，符号可能与板上程序不同。

配对通过不代表源码行可用。CI Release ELF 可能缺少行号；需要源码断点时应在允许的隔离台架上使用同次构建并已验证写入的带调试信息版本，不能给 Release 固件套用另一份 `size-debug` ELF。Keil 镜像请使用原配的 AXF。

即使设置了 `-noreset -noir -nohalt` 并覆盖了 [Cortex-Debug 的默认附加命令](https://github.com/Marus/cortex-debug/blob/master/src/jlink.ts)，GDB 连接、探针驱动和断点仍可能暂停目标。必须保持连续运行时不要附加；换工具版本后在隔离台架确认 GDB 日志和实板状态。

- 原生 Keil 的应用与 Boot 均为 STM32F407ZE（512 KiB），不绑定具体探针。有多支探针时先在 Options for Target → Debug → Settings 确认设备。F7 只编译。原生 Keil 的 Ctrl+F5 默认不更新 Flash、不下载代码，只用 `LOAD %L INCREMENTAL NOCODE` 加载本工程 AXF 符号。要烧入已确认的映像，用 **Flash → Download**；只想看板上已有程序则不要点 Download，并先确认 AXF 确实对应它。
- **不下载不代表不影响运行**：驱动的 Connect / Reset after Connect 会决定是否复位；要求保留现场时先核对该选项，正常附加也可能短暂停核。不要用另一个构建的 AXF 显示出的源码行当作现场证据。Boot 入口若已经运行过去，只在允许复位的隔离台架上重现。

[Arm µVision LOAD：NOCODE、INCREMENTAL 与 %L](https://www.keil.com/support/man/docs/uv4/uv4_cm_load.asp)；[J-Link 的连接/复位选项](https://www.keil.com/support/man/docs/jlink/jlink_conf_debug.asp)。
