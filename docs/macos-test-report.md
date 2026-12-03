# PaperCrate macOS 应用测试与性能验收报告

**测试主机**：macOS 27.0 (`BuildVersion 26A428`)，Apple Silicon (`arm64`)  
**测试对象**：`PaperCrate.app` (`1.1.0`, `arm64`)、`PaperCrate-macOS-arm64.dmg`、Python/Node/Swift/Firmware 单元测试套件

---

## 1. 自动化单元测试与协议回归

| 测试套件 | 命令 | 结果 |
| --- | --- | --- |
| Firmware 姿态状态机 C99 单测 | `clang -std=c99 ... test_posture_fsm.c posture_fsm.c` | **已通过**（6/6） |
| Firmware 轻量 JSON 解析 C99 单测 | `clang -std=c99 ... test_mini_json.c mini_json.c` | **已通过** |
| Python Bridge 套件（渲染/API/播放器/凭证/安全/缓存/网络/镜像） | `PYTHONPATH=src .venv/bin/pytest -v tests/` | **已通过**（24/24） |
| `ncm-api` 语法与路由/校验单测 | `node --check ncm-api/server.mjs && node --test tests/test_ncm_api.mjs` | **已通过** |
| `run.sh` 与打包脚本语法检查 | `bash -n run.sh` 等 5 个脚本 | **已通过** |
| Swift `PaperCrateCore` 原生单元测试 | `swift run ... PaperCrateCoreTestRunner` | **已通过**（8/8） |
| Swift `x86_64` 交叉编译验证 | `swift build -c release --triple x86_64-apple-macosx13.0` | **已通过**（产物 `x86_64`, `minos 13.0`） |

## 2. 打包完整性、签名与隔离安装测试

| 检查项 | 方法与条件 | 实际结果 |
| --- | --- | --- |
| Bundle 结构与 Mach-O 审计 | `verify_bundle.sh PaperCrate.app arm64` | **已通过**：扫描 59 个 Mach-O 文件，0 个 Homebrew 外部动态库依赖，0 错误（2 条可选 `media-control` `minos 27.0` 提示） |
| 代码签名校验（本地 ad-hoc） | `codesign --verify --deep --strict` | **已通过**（本地 ad-hoc 有效；**未公证**，非 Developer ID） |
| DMG 构建与挂载校验 | `build_dmg.sh` + `shasum -a 256 -c` + `hdiutil attach` | **已通过**：`127 MB` DMG，SHA256 `d987e969...` 校验通过，含 `PaperCrate.app`、`Applications` 软链与许可证文件 |
| 无 Python/Node/Homebrew 隔离环境 + 中文空格路径 | `smoke_test_bundle.py`（拷贝至 `PaperCrate 测试 路径`，`PATH=/usr/bin:/bin:/usr/sbin:/sbin`） | **已通过**：内置 Python `3.10.16` 与 Node `v22.14.0` 正常启动；`/api/health` (`378 B`)、`/api/admin/status`、`mono 48000 B`、`gray4 96000 B` 正常；`~/Library/Logs/PaperCrate/bridge.log` 创建成功；Bundle 保持只读且签名未被破坏；关闭后零孤儿进程 |
| 原生 GUI 可执行文件启动与退出 | `env -i HOME=... PATH=/usr/bin:/bin:/usr/sbin:/sbin PaperCrate -bridgePort 18787 -ncmApiPort 18788` | **已通过**：`PaperCrate` 自动拉起 `node` 与 `python3.10`，`/api/health` 就绪，`SIGTERM` 后全部退出，零残留进程 |
| `media-control` 能力探测 | 内置 `media-control test` | **已通过**（macOS 27.0 上退出码 `0`） |

## 3. 实测性能数据（`benchmark_perf.py`，10 秒空闲采样）

| 指标 | 初始参考目标 | 实测结果 | 备注 |
| --- | --- | --- | --- |
| 冷启动至 Bridge 可用时间 | `< 5 s` | **`3.859 s`** | **达标**（包含启动 Node `ncm-api` 与 Python FastAPI） |
| 空闲平均 CPU 占用（Node + Python） | `< 1%` | **`0.41%`** | **达标** |
| 空闲平均 RSS 内存（Node + Python） | `<= 150 MB` | **`195.25 MB`**（Node `111.06 MB` + Python `84.19 MB`） | **未达 150 MB 理想目标**：主要因 `@neteasecloudmusicapienhanced/api` 启动时一次性全量 `require` 数百个接口模块占 ~111 MB；原样保留业务框架暂未拆包 |
| 原生 Swift 外壳进程 RSS（启动态） | — | **`~56.8 MB`** (`58176 KB`) | 轻量 AppKit 外壳 |
| 墨水屏帧渲染耗时（首次未命中缓存） | — | **`129.13 ms`** | `800×480 gray4` |
| 墨水屏帧渲染耗时（LRU 缓存命中） | — | **`2.19 ms`** | 提速约 **59 倍** |
| 应用体积 | — | `.app` **`228 MB`** / `.dmg` **`127 MB`** | 含独立 Python 3.10、Node v22.14.0 与全部依赖 |

## 4. 实机固件烧录与端到端联调验收（2026-12-03 补充实测）

在宿主机（macOS 27.0 `26A428` / `arm64`）连接 Seeed Studio reTerminal Sticky（串口 `/dev/cu.usbmodem5C843369951`）并直接启动原生 `PaperCrate.app` 进行联调：

- **串口固件烧录（保留 NVS 配网，未执行 `erase-flash`）**：
  - `idf.py -B ../../../../../.codecraft/builds/reterminal-sticky/epd_hello -p /dev/cu.usbmodem5C843369951 flash`
  - 写入 `1007488` 字节（压缩后 `644866` 字节）至 `0x00010000`，耗时 `15.6 s`（`515.9 kbit/s`），Hash 校验通过。
- **串口启动与外设/网络日志实测**：
  - `sticky_i2c1: LSM6DS3TR-C ready (WHO_AM_I=0x6A)`、`BQ27220 fuel gauge ready`、`sticky_touch: GT911 touch ready at 0x5D`。
  - `sticky_wifi: STA got IP: 192.168.17.243`，连接至 `PaperCrate.app` 伴侣端 `192.168.11.153:8787`。
  - `bsp_epd: e-paper gray4 refresh in 1217 ms`（4 级灰阶屏幕刷新成功）。
- **Mac 原生应用侧联调观测**：
  - 通过 LaunchServices 启动 `PaperCrate.app` 后，自动无损迁移旧版 `cookie.local.json` 至 Keychain 并同步 `14` 张私人唱片架专辑，注册 mDNS `PaperCrate-M1Pro._papercrate._tcp.local. -> 192.168.11.153:8787`。
  - 设备上电同步后，`GET /api/health` 实测切换为 `mode: "album_player"`, `playing: true`, `album_name: "Begin Again (Music From and Inspired By the Original Motion Picture)"`, `track_title: "Lost Stars"`, `artist: "Adam Levine"`, `frame_ver: 5`。

## 5. 未测试场景（诚实记录）

- **人工交互与跨系统/跨硬件环境**：macOS 13 / 14 / 15 / 26 与 Intel `x86_64` Mac 当前无物理机环境，均标记为**未测试**，待 GitHub Actions `macos-15` / `macos-15-intel` 及真机补测。
- **长时间休眠/跨夜运行与多台 Mac mDNS 实战**：当前仅完成进程级单实例/启停/多循环测试，跨夜连续运行与真实 Wi-Fi 切换测试尚未在多机局域网中执行。
