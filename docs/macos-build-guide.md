# PaperCrate macOS 构建指南

## 1. 构建前提

- macOS 13+ 主机（支持 Apple Command Line Tools 或完整 Xcode；本机已验证 macOS 27.0 + Swift 6.4.2 CLT）。
- Python 3.10 独立发行版（如 `uv python install cpython-3.10.16-macos-aarch64-none` 或 `--python-dir` 指定路径）及已安装 `mac-bridge/requirements.txt` 的对应架构 `site-packages`。
- Node.js v22 LTS 官方独立二进制压缩包（或本机 Node + 自动 dylib 重定位）。
- `mac-bridge/ncm-api/node_modules` 已安装生产依赖（`npm ci --omit=dev`）。

## 2. 一键构建 `PaperCrate.app`

```bash
cd PaperCrate
bash mac-bridge/packaging/build_app.sh --arch arm64
```

常用参数（参考 `mac-bridge/packaging/build_app.sh`）：

- `--arch arm64|x86_64`：指定目标 CPU 架构（跨架构构建需同时传入对应架构的 `--python-dir`、`--site-packages` 与 `--node-tarball`）。
- `--sign-identity <Developer ID|->`：默认 `-`（本地临时 ad-hoc 签名）；正式发布传入 `Developer ID Application: ...` 证书名称，将自动启用 `--options runtime --timestamp` 与 `mac-bridge/packaging/entitlements.plist`。
- `--media-control-root <dir>`：指定要内置的 `media-control` 目录；若架构不匹配则自动跳过，保持构建可复现且运行时优雅降级。

> **Sandbox / CommandLineTools 构建说明**：在无完整 Xcode 或受限目录环境中构建 Swift 模块时，建议保留 `TMPDIR=/tmp` 与自定义模块缓存路径（`build_app.sh` 已自动配置 `/tmp/papercrate-clang-modcache` 等路径）。

## 3. 校验 Bundle 与构建 DMG

```bash
# 1) 校验目录完整性、Info.plist、所有 Mach-O 架构/minos/动态库路径及 codesign
bash mac-bridge/scripts/verify_bundle.sh mac-bridge/packaging/dist/arm64/PaperCrate.app arm64

# 2) 生成 PaperCrate-macOS-arm64.dmg 与 .sha256 校验文件
bash mac-bridge/packaging/build_dmg.sh --arch arm64
```

生成产物默认位于 `mac-bridge/packaging/dist/`（已加入 `.gitignore`，不提交至 Git）：

- `mac-bridge/packaging/dist/arm64/PaperCrate.app`
- `mac-bridge/packaging/dist/PaperCrate-macOS-arm64.dmg`
- `mac-bridge/packaging/dist/PaperCrate-macOS-arm64.dmg.sha256`

对外提供下载时，将 DMG 输出到仓库的 `downloads/` 目录并提交（README 的下载链接指向该目录）：

```bash
bash mac-bridge/packaging/build_dmg.sh --arch arm64 --app mac-bridge/packaging/dist/arm64/PaperCrate.app --out-dir downloads
```

DMG 使用 LZMA（`ULMO`）压缩，约 `56 MB`；GitHub 拒绝超过 `100 MB` 的单个文件。每次提交的 DMG 都会永久留在 Git 历史中，建议只在正式更新时替换。

## 4. 构建 `x86_64` 包说明

在 Apple Silicon 主机上已验证 Swift 主程序可通过 `--triple x86_64-apple-macosx13.0` 交叉编译，但完整打包 `x86_64` 运行时还需要 `x86_64` 架构的 Python 3.10、原生 wheel（如 `Pillow`、`pydantic_core`、`watchfiles`、`zeroconf`）及 Node.js tarball。GitHub Actions 不再打包 macOS 应用，`x86_64` 安装包需在 Intel Mac 上本地构建。
