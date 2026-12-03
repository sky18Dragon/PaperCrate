<div align="center">
  <img src="docs/assets/papercrate-icon.png" alt="PaperCrate" width="128" />
  <h1>PaperCrate</h1>
  <p><a href="README.md">English</a> | <strong>简体中文</strong></p>
</div>

基于 **Seeed Studio reTerminal Sticky（3.97 寸 SSD1677 墨水屏）** 与 macOS 伴侣端打造的 Wi-Fi 桌面电子纸唱片架，与 **网易云音乐** 深度同步。

PaperCrate 希望把数字听歌重新还原成实体唱片的仪式感：竖直拿起设备，像在唱片店端详专辑封面与腰封发行信息；选好后横放在木质底座上，就像把唱片塞入桌面 CD/DVD 机自动播放，并可直接左右滑动切歌。

---

## 产品设计与双姿态界面

通过板载六轴 IMU（`LSM6DS3TR-C`）感知摆放姿态，将「**挑碟**」与「**听歌**」严格拆分为两个独立场景：

| 维度 | 竖屏（`480×800`）· 唱片店挑碟态 | 横屏（`800×480`）· CD/DVD 播放机态 |
| --- | --- | --- |
| **体验隐喻** | 手持实体黑胶 / CD 封套端详 | 唱片已放入桌面播放机运转 |
| **封面占比** | 顶部满宽出血 `480×480` 4 级灰阶封面 | 左侧 `400×400` 4 级灰阶封面 |
| **展示信息** | 唱片架序号（`NO. 01 / 14`）、发行年月（`2000.11`）、专辑名、歌手、发行时间与收录曲数 | `PLAYING` / `PAUSED` 状态徽章、曲目序号（`01 / 10`）、当前歌曲名、歌手、曲目等分刻度条 |
| **刻意做减法** | **不显示播放状态、不显示曲目、无进度条干扰** | **不显示专辑名、不显示发行年、无书架杂讯** |
| **底部反白栏** | `横置放入播放` + 电量百分比 | `PAPERCRATE` + `USB` / 电量百分比 |

### 核心特性

- **单一私人唱片架**：去掉「近期聆听」与双书架切换，只保留你真正收藏的专辑架（`/album/sublist`）。
- **电子纸视觉与排版工艺**：
  - **去套娃边框 + 瑞士网格腰封**：借用 Sticky 本身的灰白物理外壳充当画框，放大封面占比；长标题支持两行智能折行，避免单行过早截断。
  - **双阈值抗发虚管线**：针对 SSD1677 物理灰阶较浅的特性，白底文字全部采用纯黑（`v < 165`），黑底反白条与徽章采用独立保白阈值（`v > 105`），确保 `14–16 px` 中英文字迹锐利饱满。
  - **快慢双刷策略**：竖屏翻碟使用 `1-bit` Floyd-Steinberg 快刷（约 `859 ms`）保证跟手，停留 2 秒或确认后自动升级为 4 级灰阶全局精刷（约 `1.2–1.4 s`）。
- **Mac 双模播放引擎**：
  - **`ALBUM STREAM`**：通过 `@neteasecloudmusicapienhanced/api` 拉取完整专辑曲目并由 macOS `/usr/bin/afplay` 顺序播放，不依赖脆弱的客户端界面脚本。
  - **`NETEASE SYNC`**：当你在电脑端直接使用 `NeteaseMusic.app` 播放时，通过 `media-control` 自动接管封面同步与播放控制。
- **零接触 SoftAP 配网**：
  - 支持 **`PaperCrate-Setup`** 热点（`http://192.168.4.1`）网页配网，带快速 2.4 GHz Wi-Fi 预扫描与 NVS 掉电记忆。

---

## 系统架构

```text
网易云音乐 ──▶ mac-bridge (macOS) ──▶ 2.4 GHz Wi-Fi ──▶ reTerminal Sticky (ESP32-S3)
               ├─ ncm-api (:8788)      HTTP JSON +       ├─ LSM6DS3TR-C 姿态状态机
               ├─ FastAPI (:8787)      48 KB / 96 KB     ├─ GT911 触控滑动与轻点
               ├─ Pillow 墨水屏渲染    原始帧缓冲直刷    ├─ 8 MB PSRAM 帧缓存
               └─ afplay / media-control                 └─ 3.97" SSD1677 + BQ27220 电量计
```

---

## 快速开始

### 1. 启动 Mac 伴侣服务

```bash
cd PaperCrate
./mac-bridge/run.sh
```

- 用浏览器打开终端打印的本地控制台地址（`http://127.0.0.1:8787`，支持实时切换**横屏 / 竖屏** 4 灰阶预览）。
- 点击 **「网易云扫码登录」** 并使用网易云音乐手机 App 扫码登录（登录凭证仅保存在已加入 `.gitignore` 的 `.local/cookie.local.json` 中）。

### 2. 为 reTerminal Sticky 首次配网

1. 通过 USB-C 给 Sticky 通电（首次运行自动进入配网，之后随时可通过开机按住 `UP` 或同时长按 `UP + DOWN` 2 秒重新配网）。
2. 手机或电脑连接 **`PaperCrate-Setup`** Wi-Fi 热点，浏览器打开 `http://192.168.4.1`。
3. 选择/输入家里的 **2.4 GHz Wi-Fi** 名称与密码，以及 `run.sh` 打印的 **Mac 局域网 IP**（默认端口 `8787`），保存重启即可。

### 3. 日常交互指南

| 操作 | 响应动作 |
| --- | --- |
| **横放在底座** | 切换为 `800×480` CD 播放机界面并自动播放/恢复当前专辑 |
| **竖直拿起** | 暂停播放并切换为 `480×800` 唱片封套信息界面 |
| **桌面平放（`\|az\| > 0.88g`）** | 保持当前播放状态，避免意外切换 |
| **横屏左右滑动** | 直接切换当前专辑的**上一首 / 下一首**歌曲 |
| **竖屏滑动 / 轻倾 / `UP` / `DOWN` 短按** | 预览上一张 / 下一张专辑（`1-bit` 快刷），停留 2 秒自动确认（或直接横放立即开播） |
| **轻点屏幕** | 立即确认当前预览中的专辑 |
| **短按 AI 键** | 手动触发一次全屏 4 级灰阶精刷 |
| **长按 AI 键 2 秒** | 进入深度休眠（按按键唤醒） |
| **同时长按 UP + DOWN 2 秒** | 重新进入 `PaperCrate-Setup` 配网界面 |

---

## 开发、编译与验证

### 固件编译与烧录（`esp-idf/reterminal-sticky`，ESP-IDF `v6.0.2`）

```bash
source ~/.espressif/v6.0.2/esp-idf/export.sh
cd firmware
codecraft lock-project .
codecraft build-project .

# 查看 USB 串口号并烧录（切勿使用 erase-flash）
ls /dev/cu.usbmodem*
cd devices/reterminal-sticky/targets/examples/epd_hello
idf.py -B ../../../../../.codecraft/builds/reterminal-sticky/epd_hello -p /dev/cu.usbmodem<SERIAL> flash
```

### 主机 C99 与 Mac Bridge 自动化测试

```bash
# 主机 C99 单元测试（姿态状态机 + 轻量 JSON 解析器）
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

# Mac Bridge 语法检查与 pytest 测试套件
node --check mac-bridge/ncm-api/server.mjs
bash -n mac-bridge/run.sh
cd mac-bridge && PYTHONPATH=src .venv/bin/pytest -v tests/
```

---

## 目录结构与技术文档

```text
PaperCrate/
├── firmware/     # CodeCraft ESP-IDF v6.0.2 工程（外设驱动、姿态状态机、Wi-Fi/HTTP 同步、EPD 系统页）
├── mac-bridge/   # FastAPI 伴侣服务端、Pillow 1-bit/gray4 墨水屏渲染器、ncm-api Node 服务
├── protocol/     # HTTP/WebSocket JSON 与 48 KB/96 KB 帧缓冲通信协议（spec.md）
└── docs/         # 需求规格、M0 硬件与网易云验证、M4 验收报告
```

- 通信协议规范：[`protocol/spec.md`](protocol/spec.md)
- 需求规格说明：[`docs/requirements.md`](docs/requirements.md)
- M0 网易云与 Mac 端验证：[`docs/m0-poc-report.md`](docs/m0-poc-report.md)
- M0 硬件屏幕与 IMU 校准：[`docs/m0-hw-poc-report.md`](docs/m0-hw-poc-report.md)
- M4 验收报告：[`docs/m4-acceptance-report.md`](docs/m4-acceptance-report.md)

## 里程碑进展

- [x] **M0**：仓库初始化 + Mac 端网易云音乐 PoC + Sticky 屏幕与 IMU 硬件校准
- [x] **M1**：Sticky 底层驱动（电源锁存、GT911 触控、I2C1 IMU/BQ27220、双模 EPD）与姿态状态机
- [x] **M2**：Mac 后台伴侣服务（`media-control`、私人唱片架抓取、4 灰阶抖动渲染、WS/HTTP + mDNS）
- [x] **M3**：端到端 Wi-Fi 配网（`PaperCrate-Setup`）、PSRAM 封面缓存、横竖屏 UI 与驻留自动播放
- [x] **M4**：真机联调调优、非阻塞异步播放修复与 `v1.0.0` 发布验收
- [x] **v1.1**：唱片店挑碟 / CD 机播放双姿态体验重构、单书架聚焦、横屏滑屏切歌与 SSD1677 双阈值锐化排版
