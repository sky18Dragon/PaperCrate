[English](README.md)

# reterminal-sticky: epd_hello

使用 CodeCraft CLI 0.5.1（契约 4）。项目不包含 CodeCraft Python 运行时或 Rust 源码。

`codecraft verify-project .` 检查源码，不安装工具。首次构建前，激活声明的平台工具链并运行 `codecraft lock-project . --toolchain`，然后运行 `codecraft build-project .`。审查应用修改后运行 `codecraft lock-project .`。构建不会烧录。

CLI 更新与项目及源码更新独立。codecraft.lock 保留最初导入来源。硬件修订和实体兼容性在独立验证前保持未知。
