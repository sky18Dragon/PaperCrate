# PaperCrate macOS 原生应用架构设计

## 1. 总体架构：Native Shell + Bridge Core

```text
+-------------------------------------------------------------------+
| PaperCrate.app (Swift + AppKit, LSUIElement=true, macOS 13.0+)    |
|  - AppDelegate / StatusPopover / QRLogin / Preferences / Logs     |
|  - BridgeServiceManager (flock 单实例, 进程组管理, 端口与健康检查)   |
|  - NetworkAndPowerMonitor (NWPathMonitor + didWakeNotification)   |
|  - KeychainStore (Security.framework) + CredentialSocket (0600)   |
+------------------------------+------------------------------------+
                               |
          +--------------------+--------------------+
          v                                         v
+------------------------+             +----------------------------+
| Node.js v22.14.0 LTS   |             | Python 3.10.16 Standalone  |
| ncm-api/server.mjs     | <---------- | papercrate.server          |
| 127.0.0.1:8788         |   HTTP      | FastAPI + Pillow + mDNS    |
+------------------------+             | 0.0.0.0:8787               |
                                       +-------------+--------------+
                                                     |
                                  +------------------+------------------+
                                  v                                     v
                         /usr/bin/afplay                     media-control (可选)
                         (直接专辑播放)                       (NeteaseMusic 镜像)
```

## 2. 目录组织与数据路径隔离

### 2.1 `.app` Bundle 内部结构（只读）

```text
PaperCrate.app/Contents/
├── Info.plist                              # LSUIElement=true, NSLocalNetworkUsageDescription
├── PkgInfo
├── MacOS/PaperCrate                        # Swift 原生可执行文件
└── Resources/
    ├── AppIcon.icns
    ├── THIRD_PARTY_LICENSES.txt
    ├── assets/                             # favicon.png, papercrate-icon.png
    └── runtime/
        ├── manifest.json
        ├── bridge-src/papercrate/          # Python Bridge 核心业务源码
        ├── python/                         # 独立 Python 3.10.16 运行时 + 裁剪后 site-packages
        ├── node/bin/node                   # 官方独立 Node.js v22.14.0 二进制
        ├── ncm-api/                        # server.mjs + 生产依赖 node_modules
        └── media-control/                  # 可选 media-control + MediaRemoteAdapter.framework
```

### 2.2 用户运行数据目录（App Mode）

当 `PAPERCRATE_APP_MODE=1` 时，Python 与 Swift 严格遵循 macOS 标准路径，绝不写入 `.app` Bundle：

- 应用数据与状态：`~/Library/Application Support/PaperCrate/`（`pids.json`、`papercrate.lock`、`cred.sock`、`.migrated_v1`）
- 封面与音频缓存：`~/Library/Caches/PaperCrate/covers/` 与 `audio/`（`0600` 原子写入，默认 512 MB LRU 淘汰）
- 轮转日志：`~/Library/Logs/PaperCrate/`（`app.log`、`bridge.log`、`ncm-api.log`，单文件 5 MB 轮转）
- 用户偏好：`UserDefaults`（`com.papercrate.mac`）
- 敏感凭证：macOS Keychain（service `com.papercrate.mac`，account `ncm_cookie`）

开发模式（直接运行 `./mac-bridge/run.sh` 或 `pytest`）未设置 `PAPERCRATE_APP_MODE=1`，仍使用 `mac-bridge/.local/` 与 `mac-bridge/.cache/`，保持原有工作流不变。

## 3. 服务生命周期与故障恢复

`BridgeServiceManager` 按 9 步有序启动并守护子进程：

1. 发现并校验内置 `python3`、`node`、`bridge-src`、`ncm-api/server.mjs` 完整性。
2. 通过 `fcntl(F_SETLK)` 获取 `papercrate.lock` 单实例锁；若存在上次异常退出遗留的 `pids.json`，校验 `ps -p <pid> -o args=` 确认确属 `papercrate.server` 或 `ncm-api/server.mjs` 后再清理孤儿进程。
3. 检测 `ncmApiPort` 与 `bridgePort` TCP 连通性；若端口被第三方程序占用，立即报错提示用户调整端口，**绝不误杀其他应用进程**。
4. 启动 `0600` 权限 Unix Domain Socket（`cred.sock`），使用每次启动随机生成的 24 字节 `adminToken` 鉴权，由 Swift 主进程统一代理 Keychain 读写（避免 Python 子进程访问 Keychain 触发系统弹窗）。
5. 独立进程组启动内置 `node ncm-api/server.mjs`（仅监听 `127.0.0.1`），并清理 `PATH` 为 `/usr/bin:/bin:/usr/sbin:/sbin`。
6. 轮询 `http://127.0.0.1:<ncmPort>/health`（超时 15 秒）。
7. 独立进程组启动 `python3 -s -m papercrate.server`。
8. 轮询 `http://127.0.0.1:<bridgePort>/api/admin/status`（超时 15 秒），确认 FastAPI 与 mDNS 初始化结果。
9. 启动后每 3 秒通过 `/api/admin/status` 同步状态；子进程意外退出时采用指数退避（`1s -> 2s -> 4s`），120 秒内最多自动重启 3 次。退出应用时向两个子进程组发送 `SIGTERM`（含 `afplay` 子进程），超时 2 秒后兜底 `SIGKILL`。

旧版 `mac-bridge/run.sh` 已修复原有 `exec uvicorn` 导致 `cleanup()` 无法触发的缺陷，改为前台跟踪 `UVICORN_PID` 与 `NCM_PID` 并统一回收。

## 4. 网络、安全与设备协议兼容性

### 4.1 网络与休眠适应

- `network_utils.py` 通过 `libc getifaddrs` 枚举活跃 IPv4 接口，过滤 `lo*`、`utun*`、`awdl*`、`llw*`、`bridge*` 及代理网段 `198.18.0.0/15`，支持 Wi-Fi、有线以太网、USB 网卡与手动 IP 覆盖。
- `MdnsManager` 支持多台 Mac 同网段冲突时的后缀重试（`PaperCrate-<host>-2..4._papercrate._tcp.local.`）。
- Swift 侧 `NetworkAndPowerMonitor` 监听 `NWPathMonitor` 与 `NSWorkspace.didWakeNotification`，网络或休眠恢复后触发 `/api/admin/network/refresh` 重新解析局域网 IP 并刷新 mDNS 广播（不阻止系统正常休眠）。

### 4.2 安全边界与固件兼容

- **设备协议兼容（Sticky v1）**：`/api/health`、`/api/cmd`、`/api/shelf`、`/api/frame/current`、`/api/shelf/{kind}/{index}/frame` 与 `/ws` 保持原 JSON 键名、帧格式（48000 / 96000 字节）与 `/api/health` < 512 字节体积约束，确保既有固件 `bridge_client.c`（`char resp[1024]`）零修改兼容；同时支持通过设置 `PAPERCRATE_DEVICE_TOKEN` 开启设备 Token 校验。
- **管理与账户接口隔离**：`/`、`/favicon.png`、`/api/auth/*`、`/api/shelf/refresh`、`/api/preview.png` 与 `/api/admin/*` 强制限制仅允许环回地址（`127.0.0.1` / `::1`）访问，校检 `Host`、`Origin` / `Sec-Fetch-Site` 与 `X-PaperCrate-Admin-Token`，阻断局域网越权与跨站 CSRF。
- **Web 控制台防 XSS**：将原先 `innerHTML` 拼接改为 `document.createElement` + `textContent` 安全构造 DOM，并附加 `Content-Security-Policy` 响应头。
- **日志脱敏**：Swift 与 Python 双端日志过滤器均自动将 `MUSIC_U`、`__csrf`、`NMTID`、`X-NCM-Cookie` 与 Admin/Device Token 替换为 `[REDACTED]`。
