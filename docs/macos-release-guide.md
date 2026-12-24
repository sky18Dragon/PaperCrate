# PaperCrate macOS 正式签名、公证与发布指南

> **重要声明**：当前开发环境中未配置 Apple Developer ID 签名证书，本地生成的 `PaperCrate.app` 与 `PaperCrate-macOS-arm64.dmg` 仅采用**临时 ad-hoc 签名（`--sign -`）**，**未经过 Apple 公证（Notarization）与 Gatekeeper 正式发布验证**，仅用于本地开发与测试。正式面向公众分发前，请按本指南完成 Developer ID 签名、公证与装订（Stapling）。

## 1. 正式发布前置条件

1. 加入 Apple Developer Program，并导出 **Developer ID Application** 证书（`.p12`）。
2. 在 App Store Connect / Apple ID 生成用于 `xcrun notarytool` 的 App-Specific Password，记录 `APPLE_ID`、`APPLE_TEAM_ID`。
3. 将证书导入本机钥匙串，并在终端设置 `APPLE_ID`、`APPLE_TEAM_ID`、`APPLE_APP_PASSWORD` 环境变量（勿写入仓库）。

## 2. Hardened Runtime 与内嵌签名顺序

Python 与 Node.js 运行时需要 JIT 与动态扩展加载能力，`mac-bridge/packaging/entitlements.plist` 声明了必要授权：

- `com.apple.security.cs.allow-jit`
- `com.apple.security.cs.allow-unsigned-executable-memory`
- `com.apple.security.cs.disable-library-validation`

`mac-bridge/packaging/build_app.sh` 严格按**自底向上**顺序签名所有内嵌组件，再签外层 `.app`：

1. `runtime/` 内所有 `.dylib` 与 `.so`
2. `MediaRemoteAdapter.framework` 与 `MediaRemoteAdapterTestClient`（若内置）
3. `python3.10` 与 `node` 可执行文件
4. `PaperCrate.app`（携带 `--options runtime --timestamp --entitlements entitlements.plist`）

## 3. 本地正式签名、公证与 Gatekeeper 验收命令

```bash
SIGN_ID="Developer ID Application: Your Name (TEAMID)"

# 1) 构建 arm64 应用与 DMG
bash mac-bridge/packaging/build_app.sh --arch arm64 --sign-identity "$SIGN_ID"
bash mac-bridge/scripts/verify_bundle.sh mac-bridge/packaging/dist/arm64/PaperCrate.app arm64
bash mac-bridge/packaging/build_dmg.sh --arch arm64

# 2) 对 DMG 签名并提交 Apple 公证
DMG="mac-bridge/packaging/dist/PaperCrate-macOS-arm64.dmg"
codesign --force --sign "$SIGN_ID" --timestamp "$DMG"
xcrun notarytool submit "$DMG" --apple-id "$APPLE_ID" --team-id "$APPLE_TEAM_ID" --password "$APPLE_APP_PASSWORD" --wait

# 3) 装订公证票据并生成校验文件
xcrun stapler staple "$DMG"
xcrun stapler validate "$DMG"
(cd mac-bridge/packaging/dist && shasum -a 256 "PaperCrate-macOS-arm64.dmg" > "PaperCrate-macOS-arm64.dmg.sha256")

# 4) 验证 Gatekeeper
spctl -a -t exec -vvv mac-bridge/packaging/dist/arm64/PaperCrate.app
```

## 4. 发布到仓库 `downloads/` 目录

macOS 应用只在本地打包，GitHub Actions 不再构建安装包。完成上述步骤后，将 DMG 与校验文件复制到 `downloads/`，提交并推送到 `main`，README 的下载链接即指向新版本：

```bash
cp mac-bridge/packaging/dist/PaperCrate-macOS-arm64.dmg{,.sha256} downloads/
(cd downloads && shasum -a 256 -c PaperCrate-macOS-arm64.dmg.sha256)
```

设备固件仍由 `.github/workflows/firmware-release.yml` 在推送 `v*` 标签时构建，并生成 **Draft GitHub Release**（需维护者确认后手动发布）。

## 5. 第三方许可证随包声明

随 DMG 与 `.app/Contents/Resources/THIRD_PARTY_LICENSES.txt` 一并分发的开源许可声明涵盖：Python (PSF-2.0)、FastAPI/Uvicorn/HTTPX (MIT/BSD)、Pillow (HPND)、zeroconf (LGPL-2.1，以独立模块形式动态加载于 `site-packages/zeroconf`)、Node.js (MIT)、`@neteasecloudmusicapienhanced/api` (MIT) 与 `media-control` (BSD-3-Clause)。
