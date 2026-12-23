# Widetemp

本仓库包含 STM32F407 应用固件、Bootloader 和 Windows Qt 上位机。

项目自有代码采用 GPL-3.0-or-later。第三方代码沿用各自目录或源文件中标注的许可证和版权声明。
源码构建要求 Qt 6；Windows 上位机发布包使用 [Qt 6.12.0](https://download.qt.io/official_releases/qt/6.12/6.12.0/single/)。
上位机 TFTP 依赖启用 TFTP 的 libcurl；本地构建与打包说明见 [Qt TFTP](widetemp-desktop/TFTP.md)。

向 `main` 推送或提交 Pull Request 会触发 GitHub Actions 构建。推送 `v*` 标签会在所有产物生成后创建 GitHub Release。

```sh
git tag -a v0.1.0 -m "v0.1.0"
git push origin v0.1.0
```

| 发布附件 | 用途 |
| --- | --- |
| `application.hex` / `application.bin` | 应用固件。烧写 BIN 时使用地址 `0x08020000`。 |
| `bootloader.hex` / `bootloader.bin` | Bootloader。烧写 BIN 时使用地址 `0x08000000`。 |
| `application.rbl` | QBoot 应用 OTA 升级包，可在上位机中选择上传。 |
| `application.elf` / `bootloader.elf` | 固件调试与符号分析。 |
| `widetemp-windows-x64.zip` | Windows x64 上位机。完整解压后运行 `Widetemp.exe`。 |
| `SHA256SUMS.txt` | 发布附件的 SHA-256 校验值。 |
