<div align="center">
  <img src="docs/assets/papercrate-icon.png" alt="PaperCrate" width="128" />
  <h1>PaperCrate</h1>
  <p><a href="README.md">English</a> | <strong>简体中文</strong></p>
</div>

基于 **Seeed Studio reTerminal Sticky（3.97 寸 SSD1677 4 阶灰度）** 与 **MindReset 小纸 Pico / Read Pico（4.7 寸 E0470 16 阶灰度）**，配合 macOS 伴侣端打造的 Wi-Fi 桌面电子纸唱片架，与 **网易云音乐** 深度同步。

PaperCrate 将「浏览挑碟」与「专注听歌」拆分为两种物理摆放姿态：竖直拿起设备，像端详实体唱片封套一样翻阅私人唱片架与发行信息；选好后横放在桌面底座上，就像把唱片放入桌面 CD/DVD 播放机开始播放，并可直接左右滑动切换曲目。

---

## 支持的硬件规格

| 设备 | 屏幕与 Profile | 分辨率与帧格式 | SDK 与固件工程 | 传感器与交互 |
| --- | --- | --- | --- | --- |
| **Seeed Studio reTerminal Sticky** | `3.97"` SSD1677（`reterminal-sticky-v1`） | `480×800`，`mono`（`48 KB`）/ `gray4`（`96 KB`） | [firmware/](firmware/)（`esp-idf/reterminal-sticky`，ESP-IDF `v6.0.2`） | 六轴 `LSM6DS3TR-C`（姿态+轻倾）、`GT911` 触控、`UP`/`DOWN`/`AI` 按键、`BQ27220` |
| **MindReset 小纸 Pico（Read Pico）** | `4.7"` E0470（`read-pico-v1`） | `1216×684`，`mono`（`104 KB`）/ `gray16`（`416 KB`） | [firmware-read-pico/](firmware-read-pico/)（`esp-idf/read-pico`，ESP-IDF `v6.1`） | 三轴 `SC7A20H`（纯加速计姿态+横屏 180° 自动翻转）、`CST836U` 触控与底座 `KEY1`/`KEY2`/`KEY3`、`CW32L010` PMU 与出厂 VCOM |

---

## 产品设计与双姿态界面

通过板载六轴 IMU（`LSM6DS3TR-C`）识别设备姿态，自动在两个专精视图间切换界面与交互逻辑：

| 维度 | 横屏（`800×480`）· Cover Flow 唱片架 | 竖屏（`480×800`）· 正在播放 |
| --- | --- | --- |
| **体验隐喻** | 在唱片架前左右翻找唱片 | 手里拿着正在听的那张 CD |
| **封面排版** | 居中 `300×300` 主封面，左右各最多 2 张透视倾斜的相邻专辑并带地面倒影 | 3D 亚克力 CD 盒 + `276×276` 内页封面 |
| **展示信息** | 专辑名、歌手 | 歌名、歌手 — 专辑、**接下来播放**（后 2 首）、专辑进度条（`第 6 首` / `共 19 首`） |
| **操作** | 滑动 / 轻倾切换专辑 | 底部无边框图标按键：上一首 / 播放暂停 / 下一首（参照 Apple HIG 正在播放页）；轻点"接下来播放"中的一行直接跳到该曲 |
| **界面框架** | 无顶部标题与底部黑框；右上角仅显示电池图标（无百分比） | 无底部黑框；右上角仅显示电池图标（无百分比） |

### 核心功能

- **私人唱片架（`私人唱片架`）**：
  - 扫码登录后通过 `/album/sublist` 同步你在网易云音乐收藏的专辑列表。
  - 登录前内置 3 张公开兜底专辑，开箱即可直接渲染真实唱片封面与排版效果。
- **电子纸渲染与显示管线**：
  - **无边框瑞士网格排版**：以 Sticky 的物理外壳充当画框，配合满宽封面与长标题 2 行自适应折行，保持版面平衡。
  - **双阈值抗发虚量化**：针对 `SSD1677` 墨水屏特性，白底正文统一量化为纯黑（`v < 165`），黑底反白条与状态徽章使用独立保白阈值（`v > 105`），保证 `14–16 px` 中英文字迹锐利清晰。
  - **快慢双刷与 PSRAM 帧缓存**：切碟浏览先使用 `1-bit` Floyd-Steinberg 快刷帧（`48 KB`），停留 `2 s`（或轻点屏幕确认）后自动升级为 4 级灰阶精刷帧（`96 KB`）；ESP32-S3 端内置 16 槽位 PSRAM LRU 缓存。
  - **固件原生系统页**：设备端原生绘制 `PAPERCRATE WIFI SETUP`、`CONNECTING WIFI...`、`WAITING FOR MAC BRIDGE`、`INCOMPATIBLE BRIDGE` 与 `PAPERCRATE SLEEPING`（小纸 Pico 断网时支持保留最后一张封面的 `OFFLINE` 底部提示条）。
- **Mac 双模播放引擎**：
  - **直接专辑播放**：通过本地 Node `@neteasecloudmusicapienhanced/api` 服务（`:8788`）拉取完整专辑曲目与音频流，缓存在 `.cache/audio/` 并由 macOS `/usr/bin/afplay` 顺序播放。
  - **网易云桌面端镜像**：当你在 Mac 上直接使用 `NeteaseMusic.app` 播放时，通过 `media-control` 自动同步歌曲信息与封面，并转发播放、暂停、上一曲、下一曲控制。
- **本地 Web 控制台与局域网发现**：
  - 提供 FastAPI 本地控制台（`http://127.0.0.1:8787`），支持网易云扫码登录、刷新唱片架、播放控制、点击专辑列表开播，以及**横屏 / 竖屏** 4 级灰阶实时预览。
  - Mac 端通过 mDNS 发布 `_papercrate._tcp.local.` 服务。Sticky 和小纸 Pico 通过配网页保存的 Mac 地址连接。
- **SoftAP 网页配网与电源管理**：
  - 支持 **`PaperCrate-Setup`** 热点配网门户（`http://192.168.4.1`），具备 `2.4 GHz` Wi-Fi 快速预扫描与 NVS 持久化保存。
  - 每 `15 s` 轮询 `BQ27220` 电量计与 USB-C 外接供电状态，在电池与 USB 供电间自动切换 Wi-Fi 节能策略，并支持深度休眠与 `AI` 键唤醒。

---

## 系统架构

```text
网易云音乐 ──▶ mac-bridge (macOS) ──▶ 2.4 GHz Wi-Fi ─┬─▶ reTerminal Sticky (ESP32-S3, IDF v6.0.2)
               ├─ ncm-api (:8788)      HTTP v2 +     │   └─ LSM6DS3TR-C + GT911 + 3.97" gray4
               ├─ FastAPI + mDNS (:8787) 多设备帧    └─▶ 小纸 Pico / Read Pico (ESP32-S3, IDF v6.1)
               ├─ Pillow mono/gray4/gray16               └─ SC7A20H 纯加速计 + CST836U + 4.7" gray16
               └─ afplay / media-control
```

---

## 快速开始

### 1. 安装并启动 PaperCrate Mac 菜单栏伴侣应用

1. 下载对应架构的安装包 **`PaperCrate-macOS-arm64.dmg`**（Apple Silicon）或 **`PaperCrate-macOS-x86_64.dmg`**（Intel），系统需 **macOS 13.0 Ventura 或更高版本**，普通用户无需安装 Python、Node.js 或 Homebrew。
2. 双击打开 `.dmg`，将 **`PaperCrate.app`** 拖入 **`/Applications`** 应用程序文件夹。
3. 双击启动 **`PaperCrate.app`**，应用将自动出现在 macOS 顶部菜单栏，并拉起后台服务（`:8787`）与本地网易云接口（`:8788`）。
4. 点击菜单栏图标：
   - 点击 **「网易云扫码登录」** 使用手机网易云音乐 App 扫码同步私人唱片架。
   - 在面板点击 **「复制连接地址」**，将 Mac 的局域网地址填入设备配网页面。
   - 点击 **「打开私人唱片架 / 打开 Web 控制台」**（`http://127.0.0.1:8787/`）可实时预览横屏 / 竖屏 4 级灰阶效果。

> **签名提示**：本地自行构建且未配置 Apple Developer ID 证书的安装包仅采用临时 ad-hoc 签名，未经过 Apple 公证；正式对外发布请参考 [`docs/macos-release-guide.md`](docs/macos-release-guide.md)。

### 2. 为 reTerminal Sticky 配网

1. 通过 USB-C 给 Sticky 通电（首次运行无 Wi-Fi 配置时自动进入配网；之后随时可在开机时按住 `UP` 键，或任意时刻同时长按 `UP + DOWN` 键 `2 s` 重新打开配网）。
2. 用手机或 Mac 连接 **`PaperCrate-Setup`** Wi-Fi 热点，浏览器打开 `http://192.168.4.1`。
3. 选择或输入 **2.4 GHz Wi-Fi** 名称与密码，以及 `run.sh` 打印的 **Mac 局域网 IP**（端口 `8787`），保存重启即可。

### 3. 交互操作指南

| 操作 | 响应动作 |
| --- | --- |
| **横放在底座（`phi <= 25°`，稳定 `800 ms`）** | 暂停播放并切换为 `800×480` Cover Flow 唱片架 |
| **竖直拿起（`phi >= 65°`，稳定 `800 ms`）** | 切换为 `480×800` 正在播放视图并自动播放 / 恢复当前专辑（若唱片架中有待确认的预览专辑，竖起后立即开播该专辑） |
| **桌面平放（`\|az\| > 0.88g`）** | 保持当前播放状态，不触发姿态切换或轻倾切碟 |
| **横屏左右滑动** | 在唱片架上快速预览上一张 / 下一张专辑（`1-bit` 快刷），停留 `2 s` 后自动升级为 4 级灰阶（也可轻点确认，或直接竖起立即开播） |
| **横屏轻倾回正（`22°..52°`）** | 与横屏滑动相同，在唱片架上切换专辑 |
| **竖屏左右滑动** | 切换当前专辑的**上一首 / 下一首**歌曲（桌面端镜像模式下同步控制 `NeteaseMusic.app`） |
| **`UP` / `DOWN` 短按** | 在横屏或竖屏下切换上一张（`UP`）/ 下一张（`DOWN`）专辑（`1-bit` 快刷预览 → `2 s` 停留或轻点确认） |
| **轻点屏幕** | 立即确认当前预览中的专辑；竖屏下轻点上一首 / 播放暂停 / 下一首，或"接下来播放"中的一行 |
| **`AI` 短按** | 手动触发一次当前画面的全屏 4 级灰阶精刷 |
| **`AI` 长按 2 秒** | 显示休眠页并进入深度休眠（按 `AI` 键唤醒） |
| **开机按住 `UP` / 同时长按 `UP + DOWN` 2 秒** | 重新进入 `PaperCrate-Setup` Wi-Fi 配网门户 |

### 4. 小纸 Pico（Read Pico）配网与交互操作

1. 通电开机（首次无配置自动进入 `PaperCrate-Setup`；此后随时可**长按底座中间 `KEY2` 1.5 秒**或**开机按住 `KEY2`** 重新进入配网）。
2. 连接热点 **`PaperCrate-Setup`**，浏览器访问 `http://192.168.4.1`，填写 **2.4 GHz Wi-Fi** 与 Mac 局域网 IP（端口 `8787`）。

| 操作 | 响应动作 |
| --- | --- |
| **横放桌面底座（顺时针 USB-C 朝上 / 逆时针 USB-C 朝下，稳定 `800 ms`）** | 自动正向翻转 `1216×684`，暂停播放并显示 Cover Flow 专辑架（专辑名 + 歌手，右上角电池图标） |
| **竖直拿起（`KEY1`/`KEY2`/`KEY3` 在底部，稳定 `800 ms`）** | 切换为 `684×1216` 竖屏唱片盒播放视图并开播 / 恢复播放（有待确认的预览专辑时直接播放该专辑） |
| **横屏左右滑动、`KEY3` / `KEY1` 短按** | 在专辑架上切换下一张 / 上一张专辑（`mono` `MODE_DU` 快刷预览 → 停留 `2 s` 或轻点以 `gray16` 选中） |
| **竖屏左右滑动、`KEY3` / `KEY1` 短按** | 下一首 / 上一首 |
| **竖屏轻点** | 底部的上一首 / 播放暂停 / 下一首，或"接下来播放"中的一行（直接跳到该曲） |
| **`KEY2` 短按** | 竖屏：播放 / 暂停；横屏唱片架：手动触发一次 16 阶灰度 `MODE_GC16` 全屏精刷 |
| **`KEY2` 长按 `1.5 s` / 开机按住** | 进入 `PaperCrate-Setup` Wi-Fi 配网门户 |
| **电源键短按（PMU）** | 显示 `PAPERCRATE SLEEPING` 并进入浅睡（**Mac 音乐继续播放不暂停**）；再按电源键唤醒 |

---

## 开发、编译与验证

### 固件编译与烧录（`esp-idf/reterminal-sticky`，ESP-IDF `v6.0.2`）

```bash
source ~/.espressif/v6.0.2/esp-idf/export.sh
cd firmware
codecraft lock-project .
codecraft build-project .

# 查看已连接的 USB 串口并烧录（切勿使用 erase-flash）
ls /dev/cu.usbmodem*
PORT=/dev/cu.usbmodemXXXX
cd devices/reterminal-sticky/targets/examples/epd_hello
idf.py -B ../../../../../.codecraft/builds/reterminal-sticky/epd_hello -p "$PORT" flash
```

### 小纸 Pico 固件编译与烧录（`esp-idf/read-pico`，ESP-IDF `v6.1`）

小纸 Pico 使用独立的 `ESP-IDF v6.1` 环境，请勿与 Sticky 的 `v6.0.2` 混用：

```bash
source ~/.espressif/v6.1/esp-idf/export.sh
cd firmware-read-pico
codecraft lock-project . --toolchain
codecraft build-project .

# 查看 USB 串口并使用构建产物 flash_args 烧录（切勿使用 erase-flash）
ls /dev/cu.usbmodem*
PORT=/dev/cu.usbmodemXXXX
(cd .codecraft/builds/read-pico/epd_hello && \
  python -m esptool --chip esp32s3 -p "$PORT" -b 460800 --before default-reset --after hard-reset write-flash @flash_args)
```

### 主机 C99 与 Mac Bridge 测试

```bash
# Sticky 主机 C99 单元测试
clang -std=c99 -Wall -Wextra -Werror \
  -Ifirmware/devices/reterminal-sticky/targets/examples/epd_hello/main/core \
  firmware/tests/test_posture_fsm.c \
  firmware/devices/reterminal-sticky/targets/examples/epd_hello/main/core/posture_fsm.c \
  -lm -o /tmp/test_posture_fsm && /tmp/test_posture_fsm

clang -std=c99 -Wall -Wextra -Werror \
  -Ifirmware/devices/reterminal-sticky/targets/examples/epd_hello/main/core \
  firmware/tests/test_mini_json.c \
  firmware/devices/reterminal-sticky/targets/examples/epd_hello/main/core/mini_json.c \
  -o /tmp/test_mini_json && /tmp/test_mini_json

clang -std=c99 -Wall -Wextra -Werror \
  -Ifirmware/devices/reterminal-sticky/targets/examples/epd_hello/main/core \
  firmware/tests/test_now_playing_hit.c \
  firmware/devices/reterminal-sticky/targets/examples/epd_hello/main/core/now_playing_hit.c \
  -o /tmp/test_now_playing_hit && /tmp/test_now_playing_hit

# 小纸 Pico 主机 C99 单元测试（纯加速计姿态 FSM、1bpp/180° 旋转、mini_json）
clang -std=c99 -Wall -Wextra -Werror \
  -Ifirmware-read-pico/devices/read-pico/targets/examples/epd_hello/main/core \
  firmware-read-pico/tests/test_posture_fsm_accel.c \
  firmware-read-pico/devices/read-pico/targets/examples/epd_hello/main/core/posture_fsm.c \
  -lm -o /tmp/test_pico_posture && /tmp/test_pico_posture

clang -std=c99 -Wall -Wextra -Werror \
  -Ifirmware-read-pico/devices/read-pico/targets/examples/epd_hello/main/core \
  firmware-read-pico/tests/test_mono_expand.c \
  firmware-read-pico/devices/read-pico/targets/examples/epd_hello/main/core/mono_expand.c \
  -o /tmp/test_pico_mono && /tmp/test_pico_mono

clang -std=c99 -Wall -Wextra -Werror \
  -Ifirmware-read-pico/devices/read-pico/targets/examples/epd_hello/main/core \
  firmware-read-pico/tests/test_mini_json.c \
  firmware-read-pico/devices/read-pico/targets/examples/epd_hello/main/core/mini_json.c \
  -o /tmp/test_pico_json && /tmp/test_pico_json

clang -std=c99 -Wall -Wextra -Werror \
  -Ifirmware-read-pico/devices/read-pico/targets/examples/epd_hello/main/core \
  firmware-read-pico/tests/test_now_playing_hit.c \
  firmware-read-pico/devices/read-pico/targets/examples/epd_hello/main/core/now_playing_hit.c \
  -o /tmp/test_pico_np && /tmp/test_pico_np
```

### Mac Bridge 命令行开发模式与测试

如需基于源码直接调试后台服务（无需重新打包 `.app`，需本机已安装 Python 3.10+ 与 Node.js）：

```bash
cd PaperCrate/mac-bridge
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
(cd ncm-api && npm install)
# 可选：brew install media-control
cd ..
./mac-bridge/run.sh
```

运行自动化测试与原生应用本地构建：

```bash
# Mac Bridge 语法检查、Node.js、Python 与 Swift 测试
node --check mac-bridge/ncm-api/server.mjs
node --test mac-bridge/tests/test_ncm_api.mjs
bash -n mac-bridge/run.sh
cd mac-bridge && PYTHONPATH=src .venv/bin/pytest -v tests/
cd mac-bridge/macos-app && swift run PaperCrateCoreTestRunner

# 构建 PaperCrate.app 与 DMG 安装包
bash mac-bridge/packaging/build_app.sh --arch arm64
bash mac-bridge/scripts/verify_bundle.sh mac-bridge/packaging/dist/arm64/PaperCrate.app arm64
bash mac-bridge/packaging/build_dmg.sh --arch arm64
```

---

## 目录结构与技术文档

```text
PaperCrate/
├── firmware/           # Sticky ESP-IDF v6.0.2 工程（外设驱动、六轴姿态状态机、Wi-Fi/HTTP、EPD UI）
├── firmware-read-pico/ # 小纸 Pico ESP-IDF v6.1 工程（BSP/VCOM 门控、SC7A20H 纯加速计 FSM、CST836U/PMU、gray16 UI）
├── mac-bridge/         # FastAPI 伴侣服务端、多设备 Pillow 渲染器、ncm-api Node 服务、macOS 应用
├── protocol/           # 协议 v2 HTTP/WS 与 Sticky/小纸 Pico 帧缓冲规范（spec.md）
└── docs/               # 需求规格、验收报告、macOS 指南与项目视觉资源
```

- 通信协议规范：[`protocol/spec.md`](protocol/spec.md)
- 需求规格说明：[`docs/requirements.md`](docs/requirements.md) 与 [`docs/read-pico-requirements.md`](docs/read-pico-requirements.md)
- 小纸 Pico 验收报告：[`docs/read-pico-acceptance-report.md`](docs/read-pico-acceptance-report.md)
- macOS 应用产品设计：[`docs/macos-app-product-design.md`](docs/macos-app-product-design.md)
- macOS 应用架构说明：[`docs/macos-app-architecture.md`](docs/macos-app-architecture.md)
- macOS 系统与架构兼容性矩阵：[`docs/macos-compatibility-matrix.md`](docs/macos-compatibility-matrix.md)
- macOS 应用构建指南：[`docs/macos-build-guide.md`](docs/macos-build-guide.md)
- macOS 签名、公证与发布指南：[`docs/macos-release-guide.md`](docs/macos-release-guide.md)
- macOS 测试与性能验收报告：[`docs/macos-test-report.md`](docs/macos-test-report.md)
- 命令行版迁移指南：[`docs/macos-migration-guide.md`](docs/macos-migration-guide.md)
- M0 网易云与 Mac 端验证：[`docs/m0-poc-report.md`](docs/m0-poc-report.md)
- M0 硬件屏幕与 IMU 校准：[`docs/m0-hw-poc-report.md`](docs/m0-hw-poc-report.md)
- M4 验收报告：[`docs/m4-acceptance-report.md`](docs/m4-acceptance-report.md)
