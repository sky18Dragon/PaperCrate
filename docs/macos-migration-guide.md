# PaperCrate 从命令行版迁移至 macOS 原生应用指南

## 1. 存储位置变化对照

| 数据类型 | 旧版 CLI (`run.sh`) | 新版 `PaperCrate.app` (App Mode) |
| --- | --- | --- |
| 网易云登录凭证 | `mac-bridge/.local/cookie.local.json` | macOS Keychain（`com.papercrate.mac` / `ncm_cookie`） |
| 专辑封面缓存 | `mac-bridge/.cache/covers/` | `~/Library/Caches/PaperCrate/covers/` |
| 音频文件缓存 | `mac-bridge/.cache/audio/` | `~/Library/Caches/PaperCrate/audio/`（默认上限 512 MB） |
| 运行日志 | 终端标准输出 | `~/Library/Logs/PaperCrate/`（`app.log`、`bridge.log`、`ncm-api.log`） |
| 用户偏好设置 | 环境变量 | `UserDefaults`（原生偏好设置窗口管理） |

## 2. 自动无损迁移逻辑

首次启动 `PaperCrate.app` 时，应用会自动检查 macOS Keychain 是否已存在登录凭证：

- 若 Keychain 为空且检测到旧版 `cookie.local.json` 存在有效 Cookie，会**一次性将凭证导入 Keychain** 并写入标记文件 `~/Library/Application Support/PaperCrate/.migrated_v1`。
- **不会删除或覆盖旧版 `.local/cookie.local.json`**，开发者随时仍可切回 `./mac-bridge/run.sh` 进行本地调试。
- 后续版本升级 `PaperCrate.app`（替换 `/Applications/PaperCrate.app`）时，Keychain、偏好设置与缓存目录均位于用户 `~/Library/`，登录状态与配置自动保留。

## 3. 开发者保留命令行模式

原有 `./mac-bridge/run.sh` 与 `.venv` 工作流完整保留（且已修复原有 `exec` 导致 `ncm-api` 残留的问题）：

- 若同时开发调试，请先退出菜单栏中的 `PaperCrate.app`，避免 `8787`/`8788` 端口冲突。
- 也可在 `PaperCrate.app` 偏好设置中修改端口（如 `9787`/`9788`），实现与开发环境并行测试。
