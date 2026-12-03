<p align="right"><a href="README.md">English</a> · <strong>简体中文</strong></p>

# esp-idf/read-pico

设备知识：[AGENTS.md](../AGENTS.md)。硬件事实在该入口及其来源中维护。

在仓库根目录构建/检查：`codecraft validate --target esp-idf/read-pico`。

示例、原生接口引用和工具链选择见 `target.json`。构建结果与设备观测分别记录。

BSP 公共头文件位于 `bsp/include/`，实现与私有头文件位于 `bsp/src/`。每个示例拥有独立的 `bsp.cmake` 和托管依赖声明；导出项目包含该示例选择的接口及源码闭包。

## Target 实现

上游来源记录与显示刷新说明见 [reference/provenance.md](../reference/provenance.md) 与 [reference/display-refresh.md](../reference/display-refresh.md)。

`examples/epd_hello/sdkconfig.defaults` 沿用官方基线 `read_pico_firmware@6a247cc9` 的 120 MHz Flash/PSRAM 时序（依赖板上 `ZB25VQ128` 器件）。

## 工具链

`target.json` 要求 ESP-IDF 6.1、esp32s3；构建前激活该版本 SDK。

```bash
source ~/.espressif/v6.1/esp-idf/export.sh
codecraft validate --target esp-idf/read-pico
```

导出应用使用 `codecraft build-project .`；仓库级验证命令不能替代应用锁文件检查。
