# PaperCrate macOS 系统与硬件架构兼容性矩阵

> 说明：严格区分「实际运行已验证」与「仅编译/静态审计」或「当前无测试环境」。凡未在对应系统版本或硬件架构真机/虚拟机上实际运行验证的项目，均明确标注为 **未测试**。

## 1. 最低系统版本结论

- **正式最低支持版本：macOS 13.0 Ventura**（`LSMinimumSystemVersion = 13.0`）。
- **macOS 12 Monterey 阻塞原因**：
  1. Apple 已于 2024 年 9 月停止对 macOS 12 的安全更新。
  2. 原生登录自启动 API `SMAppService.mainApp` 仅自 macOS 13.0 起提供；若强行回退至已弃用的 `SMLoginItemSetEnabled` 需额外嵌入独立 Helper Bundle 并增加签名/沙盒复杂度。
  3. 当前构建链路中 `Swift` 包与系统权限说明（如 `NSLocalNetworkUsageDescription`）以 macOS 13+ 为基准。

## 2. 操作系统 × 架构兼容性矩阵

| macOS 版本 | CPU 架构 | 测试环境可用性 | 应用构建与启动 | Python / Node 内置运行 | mDNS / HTTP / WS | `media-control` 桌面镜像 | 登录自启动 (`SMAppService`) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| macOS 12 Monterey | arm64 / x86_64 | 无 | **不适用**（已设为最低 13.0） | 不适用 | 不适用 | 不适用 | 不支持（API 自 13.0 引入） |
| macOS 13 Ventura | arm64 | 无 | **未测试**（二进制 `minos 11.0/13.0`） | **未测试** | **未测试** | **未测试**（需源码以 `13.0` 重编） | **未测试** |
| macOS 13 Ventura | x86_64 | 无 | **未测试** | **未测试** | **未测试** | **未测试** | **未测试** |
| macOS 14 Sonoma | arm64 | 无 | **未测试** | **未测试** | **未测试** | **未测试** | **未测试** |
| macOS 14 Sonoma | x86_64 | 无 | **未测试** | **未测试** | **未测试** | **未测试** | **未测试** |
| macOS 15 Sequoia | arm64 | 无（CI 配置为 `macos-15`） | **未测试** | **未测试** | **未测试**（需本地网络授权） | **未测试** | **未测试** |
| macOS 15 Sequoia | x86_64 | 无（CI 配置为 `macos-15-intel`） | **未测试** | **未测试** | **未测试** | **未测试** | **未测试** |
| macOS 26 Tahoe | arm64 / x86_64 | 无 | **未测试** | **未测试** | **未测试** | **未测试** | **未测试** |
| **macOS 27.0 (`26A428`)** | **arm64** | **当前开发机真机** | **已通过**（GUI 与隔离运行均通过） | **已通过**（Python 3.10.16 + Node v22.14.0） | **已通过**（HTTP/mDNS/帧服务就绪） | **已通过**（`media-control test` 退出码 0） | **部分支持**（API 可用；本地 ad-hoc 签名未测完整重启登录） |
| macOS 27.0 | x86_64 | 无 | **部分支持**（Swift 已验证交叉编译为 `x86_64` `minos 13.0`，未运行） | **未测试** | **未测试** | **未测试** | **未测试** |

## 3. CPU 架构支持策略（arm64 与 x86_64 独立分发）

PaperCrate 选择分别交付 `PaperCrate-macOS-arm64.dmg` 与 `PaperCrate-macOS-x86_64.dmg`，**不采用简单 `lipo` 合并生成 Universal 2**：

- 应用内置了 Python `3.10.16` 及其 C/Rust 原生扩展（`Pillow` + `libfreetype`/`libjpeg`/`libwebp` 等 18 个 `.dylib`、`pydantic_core`、`watchfiles`、`uvloop`、`httptools`、`zeroconf`、`PyYAML`、`websockets`）以及 `Node.js v22.14.0` 二进制，共计近 60 个 Mach-O 文件。
- 独立架构安装包避免将体积翻倍（单架构 `.app` 为 `228 MB`、`.dmg` 为 `127 MB`），且无需 Apple Silicon 用户安装 Rosetta 2。

## 4. 内嵌 Mach-O 审计结果（`arm64` 本地构建实测）

通过 `mac-bridge/scripts/verify_bundle.sh` 对本地 `PaperCrate.app` 全部 **59 个 Mach-O 文件** 审计结果如下：

| 组件 | 实测架构 | 实测 `minos` | 外部 Homebrew/local 依赖 | 状态说明 |
| --- | --- | --- | --- | --- |
| `Contents/MacOS/PaperCrate` | `arm64` | `13.0` | 无 | **已通过** |
| Python `3.10.16` + `libpython3.10.dylib` + `site-packages` 扩展 | `arm64`（`uvloop` 含 `x86_64 arm64`） | `11.0` | 无 | **已通过** |
| 官方 `Node.js v22.14.0` | `arm64` | `11.0` | 无（已取代带 9 个 `minos 15.0` Homebrew dylib 的本地 Node） | **已通过** |
| 可选 `MediaRemoteAdapter.framework` & `TestClient`（本机 Homebrew 0.9.1） | `arm64` | `27.0` | 无（已通过 `install_name_tool` 修正 `@rpath`） | **注意**：本机 Homebrew 产物 `minos` 为 `27.0`，仅兼容 macOS 27；正式跨版本分发需在 CI 中以 `-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0` 从源码编译 `media-control`，或在旧系统自动降级为仅直接专辑播放 |

## 5. `media-control` 跨版本降级机制

- `MediaMirror.probe_capability()` 在启动/调用时自动检查：偏好开关、二进制路径可执行性、`media-control test`（及 `get` 兜底）退出码。
- 当处于 `missing` / `unavailable` / `disabled` 状态时，桌面镜像自动休眠，不产生高 CPU 轮询，**完全不影响直接专辑播放（`afplay`）、私人唱片架同步与 reTerminal Sticky 硬件通信**。
- 当镜像处于可用状态时，发送控制命令前强制核验 `bundleIdentifier == "com.netease.163music"`，防止误控 Apple Music、Spotify 或浏览器媒体播放。
