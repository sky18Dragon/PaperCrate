<div align="center">
  <img src="docs/assets/papercrate-icon.png" alt="PaperCrate" width="128" />
  <h1>PaperCrate · 私人电子纸唱片架</h1>
  <p><strong>把你的网易云音乐收藏，变成桌面上可触摸、可翻转的墨水屏唱片架与 CD 播放机</strong></p>
  <p>
    <a href="README.md">English</a> | <strong>简体中文</strong>
  </p>
  <p>
    <img src="https://img.shields.io/badge/macOS-13.0%2B%20(Apple%20Silicon%20%26%20Intel)-111111?style=flat-square&logo=apple" alt="macOS 13.0+" />
    <img src="https://img.shields.io/badge/Hardware-reTerminal%20Sticky%20%7C%20小纸%20Pico-222222?style=flat-square" alt="Supported Hardware" />
    <img src="https://img.shields.io/badge/Platform-ESP32--S3%20%7C%20Wi--Fi-333333?style=flat-square" alt="ESP32-S3" />
    <img src="https://img.shields.io/badge/UI-简体中文%20%2F%20English-444444?style=flat-square" alt="Bilingual UI" />
  </p>
</div>

**PaperCrate** 是一款为 **Seeed Studio reTerminal Sticky（3.97 寸 4 阶灰度）** 与 **MindReset 小纸 Pico / Read Pico（4.7 寸 16 阶灰度）** 打造的桌面电子纸音乐相框，通过局域网 Wi-Fi 与 macOS 伴侣应用及 **网易云音乐** 深度联动。

PaperCrate 用物理摆放姿态自然区分「挑碟」与「听歌」：

- **横放桌面（唱片架视图）**：暂停音乐，像站在唱片架前一样左右翻找你的网易云收藏专辑。
- **竖直拿起（正在播放视图）**：自动续播选中的专辑，像手里拿着正在听的那张 CD，左右轻滑或轻点屏幕即可切换曲目。

---

## 下载

| 用途 | 下载 |
| --- | --- |
| **Mac 应用**（Apple 芯片，macOS 13.0+） | [`PaperCrate-macOS-arm64.dmg`](https://github.com/sky18Dragon/PaperCrate/raw/main/downloads/PaperCrate-macOS-arm64.dmg) |
| **reTerminal Sticky 固件** | [`PaperCrate-reTerminal-Sticky-ESP32S3-merged.bin`](https://github.com/sky18Dragon/PaperCrate/releases/latest/download/PaperCrate-reTerminal-Sticky-ESP32S3-merged.bin) |
| **小纸 Pico / Read Pico 固件** | [`PaperCrate-Read-Pico-ESP32S3-merged.bin`](https://github.com/sky18Dragon/PaperCrate/releases/latest/download/PaperCrate-Read-Pico-ESP32S3-merged.bin) |

链接始终指向最新版本；Mac 安装包由本地打包后存放在 [`downloads/`](downloads/) 目录（[校验值](downloads/PaperCrate-macOS-arm64.dmg.sha256)），固件校验值见 [`SHA256SUMS.txt`](https://github.com/sky18Dragon/PaperCrate/releases/latest/download/SHA256SUMS.txt)，历史版本见 [Releases](https://github.com/sky18Dragon/PaperCrate/releases)。安装与烧录步骤见[快速上手](#快速上手普通用户指南)。

> 预编译安装包中的网易云音乐桌面端同步组件需要 macOS 27 或更高版本；更低版本的系统仍可直接播放专辑。Intel Mac 暂无预编译安装包，请[从源码构建](#1-mac-bridge-源码运行与打包)。

---

## 界面预览

以下预览图由 PaperCrate 渲染引擎按设备真实分辨率与灰阶直接输出：

<table>
  <tr>
    <th align="center" width="38%">reTerminal Sticky · 竖屏（480×800 · 4 阶灰度）<br/>3D CD 水晶盒 · 正在播放</th>
    <th align="center" width="62%">reTerminal Sticky · 横屏（800×480 · 4 阶灰度）<br/>2.5D Cover Flow 私人唱片架</th>
  </tr>
  <tr>
    <td align="center">
      <img src="docs/assets/preview-sticky-portrait.png" alt="reTerminal Sticky Portrait Now Playing" width="230" />
    </td>
    <td align="center">
      <img src="docs/assets/preview-sticky-landscape.png" alt="reTerminal Sticky Landscape Cover Flow" width="440" />
    </td>
  </tr>
  <tr>
    <th align="center">小纸 Pico / Read Pico · 竖屏（684×1216 · 16 阶灰度）<br/>3D CD 水晶盒 · 正在播放</th>
    <th align="center">小纸 Pico / Read Pico · 横屏（1216×684 · 16 阶灰度）<br/>2.5D Cover Flow 私人唱片架</th>
  </tr>
  <tr>
    <td align="center">
      <img src="docs/assets/preview-pico-portrait.png" alt="Read Pico Portrait Now Playing" width="230" />
    </td>
    <td align="center">
      <img src="docs/assets/preview-pico-landscape.png" alt="Read Pico Landscape Cover Flow" width="440" />
    </td>
  </tr>
</table>

---

## 核心亮点

- **双姿态自然交互**：竖起即播、横放即停并翻找专辑、平放桌面保持当前状态不误触；小纸 Pico 横屏还支持顺时针 / 逆时针摆放自动 180° 正向翻转。
- **实体唱片视觉质感**：
  - **横屏 2.5D Cover Flow 唱片架**：两款设备均以居中封面搭配左右透视侧翼与地面倒影，下方显示专辑名与歌手，切碟流畅直观。
  - **竖屏 3D CD 水晶盒**：带侧脊纹路与接触阴影的 CD 盒，配合歌名、专辑进度条、「接下来播放」列表（后续 3 首）与底部播放按键，结合抗发虚字形量化，墨水屏观感锐利细腻。
- **为电子纸定制的快慢双刷与抗残影引擎**：
  - **reTerminal Sticky**：切碟时先以 `1-bit` 差分快刷快速响应，自动定期清屏防残影（每 9 步触发一次清理），静止后自动升级为 4 阶灰度精刷；内置 16 槽 PSRAM 缓存。
  - **小纸 Pico**：内置 Lumi 14 温区 EPDW 波形包与 `16 阶灰度` 渲染管线，浏览时以 `MODE_DU` 快刷、停顿 2 秒或轻点升级 `MODE_GC16` / `MODE_GL16` 细腻灰阶，同时严格读取出厂 VCOM。
- **开箱即用的 macOS 菜单栏伴侣（`PaperCrate.app`）**：
  - 独立 `.dmg` 安装包（Apple Silicon，无需安装 Python / Node.js / Homebrew），常驻顶部菜单栏。
  - 支持手机网易云音乐**扫码登录**同步私人收藏专辑（未登录时自带 3 张公开示例专辑，通电即可体验）；内置**双模播放**——既可直接拉流播完整专辑，也能自动镜像同步 Mac 版 `网易云音乐` 正在播放的歌曲并转发切歌控制。
  - 内置本地 Web 控制台（`http://127.0.0.1:8787`），支持实时预览 Sticky / 小纸 Pico 画面、点击播专辑、查看连接状态。
- **中英文双语同步**：在 Mac 设置窗口或 Web 控制台一键切换 **简体中文 / English**，Mac 菜单栏与墨水屏卡片实时同步。
- **深度省电与断网保画**：
  - 启用 ESP-IDF 动态调频（DFS）、自动浅睡（Tickless Idle）、电池态 Wi-Fi `MAX_MODEM` 与 HTTP Keep-Alive；Sticky 静止时自动关闭陀螺仪并在 5 秒后令屏幕进入深睡。
  - 电池供电下横屏唱片架静置 5 分钟自动休眠并**保留当前唱片封面**（拿起设备或按按键即可唤醒）；Mac 休眠或断联时，两款设备均保留最后一张封面并仅在底部显示 `OFFLINE` 状态条；Wi-Fi 断开后会在后台自动重连（间隔 1 秒至 60 秒递增）。

---

## 支持的硬件与环境要求

### 硬件对比

| 设备 | 屏幕规格 | 灰阶与视觉风格 | 交互与传感器 | 固件工程 / SDK |
| --- | --- | --- | --- | --- |
| **Seeed Studio reTerminal Sticky** | `3.97"` SSD1677<br/>`480×800` | 4 阶灰度（`gray4`）<br/>横屏 Cover Flow + 竖屏 3D CD 盒 | 六轴 IMU（姿态）、电容触控、`UP`/`DOWN`/`AI` 按键、`BQ27220` 电量计 | [firmware/](firmware/)<br/>ESP-IDF `v6.0.2` |
| **MindReset 小纸 Pico（Read Pico）** | `4.7"` E0470<br/>`1216×684` | 16 阶灰度（`gray16`）<br/>横屏 Cover Flow + 竖屏 3D CD 盒 + Lumi 波形 | 三轴加速度计（姿态 + 横屏 180° 自动翻转）、电容触控 + 底座 `KEY1`/`KEY2`/`KEY3`、`CW32L010` PMU | [firmware-read-pico/](firmware-read-pico/)<br/>ESP-IDF `v6.1` |

### 使用前提

- **电脑**：搭载 **macOS 13.0 Ventura 或更高版本** 的 Mac（Apple Silicon / Intel 均支持）
- **网络**：Mac 与墨水屏设备处于同一局域网，且路由器提供 **2.4 GHz Wi-Fi**（ESP32-S3 仅支持 2.4 GHz 频段）
- **音乐账号**：网易云音乐账号（扫码同步你收藏的专辑；不登录也可体验内置示例专辑）

---

## 快速上手（普通用户指南）

### 第一步：安装并登录 PaperCrate Mac 伴侣应用

1. 下载安装包（Apple 芯片 Mac）：[`PaperCrate-macOS-arm64.dmg`](https://github.com/sky18Dragon/PaperCrate/raw/main/downloads/PaperCrate-macOS-arm64.dmg)
2. 双击打开 `.dmg`，将 **`PaperCrate.app`** 拖入 **`应用程序（/Applications）`** 文件夹。
3. 启动 **`PaperCrate.app`**，顶部菜单栏会出现 PaperCrate 图标，后台伴侣服务会自动就绪。
   > **首次打开提示**：若下载的是未经过 Apple 公证的社区自编译安装包，首次打开时 macOS 可能提示「无法验证开发者」。请在「系统设置 → 隐私与安全性」底部点击「仍要打开」，或在终端执行 `xattr -dr com.apple.quarantine /Applications/PaperCrate.app` 后重试。
4. 点击菜单栏 PaperCrate 图标：
   - 点击 **「网易云扫码登录」**，用手机网易云音乐 App 扫码同步你的收藏专辑。
   - 面板上方会显示 Mac 的连接地址（例如 `http://192.168.1.10:8787`），第三步配网时会用到其中的 IP。
   - 可随时点击 **「打开控制台」**（`http://127.0.0.1:8787`）在浏览器实时预览墨水屏画面。

### 第二步：为墨水屏设备烧录固件

如果你尚未烧录 PaperCrate 固件，可直接下载对应设备的合并固件（无需安装 ESP-IDF）：

- **reTerminal Sticky**：[`PaperCrate-reTerminal-Sticky-ESP32S3-merged.bin`](https://github.com/sky18Dragon/PaperCrate/releases/latest/download/PaperCrate-reTerminal-Sticky-ESP32S3-merged.bin)
- **小纸 Pico（Read Pico）**：[`PaperCrate-Read-Pico-ESP32S3-merged.bin`](https://github.com/sky18Dragon/PaperCrate/releases/latest/download/PaperCrate-Read-Pico-ESP32S3-merged.bin)

用 USB-C 数据线将设备连接至电脑，选择以下任一方式烧录：

- **方式 A（推荐，浏览器免安装）**：使用 Chrome / Edge 打开 [Espressif ESP Launchpad / Web ESPtool](https://espressif.github.io/esptool-js/)，连接设备的 USB 串口，将地址设为 **`0x0`**，选择对应的 `*-merged.bin` 点击烧录即可。
- **方式 B（命令行 `esptool`）**：
  ```bash
  # 1. 查看 USB 串口名称
  ls /dev/cu.usbmodem*

  # 2. 烧录合并固件（将 PORT 和固件文件名替换为实际值；切勿执行 erase-flash）
  python3 -m esptool --chip esp32s3 -p /dev/cu.usbmodemXXXX -b 460800 \
    --before default-reset --after hard-reset write-flash 0x0 PaperCrate-*-ESP32S3-merged.bin
  ```

> **重要提醒**：烧录时**切勿执行 `erase-flash`**（整片擦除），以免清除设备出厂校准信息或 NVS 配置。

### 第三步：连接 Wi-Fi 与 Mac

1. 设备首次开机（无已保存 Wi-Fi 时）会自动进入配网页面，屏幕显示 `PAPERCRATE WIFI SETUP`。
   - 后续如需更换网络或 Mac IP：
     - **reTerminal Sticky**：开机时按住 `UP` 键，或运行中同时长按 **`UP + DOWN` 2 秒**。
     - **小纸 Pico**：开机时按住底座中间 `KEY2`，或运行中长按 **`KEY2` 1.5 秒**。
2. 用手机或 Mac 连接名为 **`PaperCrate-Setup`** 的 Wi-Fi 热点，浏览器打开 **`http://192.168.4.1`**。
3. 选择或填写你的 **2.4 GHz Wi-Fi 名称与密码**，在「Mac Bridge 局域网 IP」中填入 **Mac 的局域网 IP**（端口保持 `8787`），点击保存。
   - **Mac 的 IP 在哪里看**：点击 Mac 菜单栏的 PaperCrate 图标，红框处就是连接地址。只填中间的 IP，不要带 `http://` 和 `:8787`。例如图中应填 `192.168.11.153`，请以你自己 Mac 上显示的为准。

   <img src="docs/assets/guide-mac-address.jpg" alt="PaperCrate 菜单栏面板，红框标出 Mac 的连接地址" width="360" />

4. 设备重启后自动连上 Mac 并渲染你的第一张唱片——现在就可以横放挑碟、竖起听歌了！

### 第四步：把喜欢的专辑放进唱片架

唱片架上的专辑来自你的网易云音乐账号，也就是手机 App 中 **「我的 → 收藏 → 专辑」** 里的内容，最多显示 30 张。只给单曲点红心，不会把整张专辑加进来。

| 1. 从歌曲找到专辑 | 2. 收藏专辑 |
| :---: | :---: |
| <img src="docs/assets/guide-song-to-album.jpg" alt="网易云音乐播放页，圈出右下角的更多按钮" width="300" /> | <img src="docs/assets/guide-save-album.jpg" alt="网易云音乐专辑页，圈出收藏按钮" width="300" /> |
| 在歌曲播放页点右下角的 **「⋯」**，再点 **「专辑」** | 在专辑页点封面下方的收藏按钮，变成 **「✓」** 就表示已收藏 |

收藏新专辑后，在 Mac 上点击菜单栏 PaperCrate 图标，进入 **「设置… → 账号与播放」**，点 **「刷新专辑库」** 即可更新唱片架。

---

## 操作与交互指南

### reTerminal Sticky（3.97 寸）

| 操作方式 | 对应功能 |
| --- | --- |
| **横放到桌面底座** | 暂停播放，切换为横屏 2.5D Cover Flow 唱片架视图 |
| **竖直拿起** | 切换为竖屏正在播放视图，自动播放 / 恢复当前专辑（若刚在唱片架预览了新专辑，竖起立刻开播） |
| **平放桌面** | 保持当前播放状态不变，防误触 |
| **横屏左右滑动屏幕** | 在 Cover Flow 唱片架中快刷翻阅上一张 / 下一张专辑（停顿 2 秒或轻点选中，竖起即播） |
| **竖屏左右滑动屏幕** | 切换当前专辑的 **上一首 / 下一首**（镜像模式下同步控制 Mac 版网易云音乐） |
| **竖屏轻点屏幕** | 点底部按键：**上一首 / 播放暂停 / 下一首**；点「接下来播放」中的一行：直接跳到该曲 |
| **横屏 `UP` / `DOWN` 短按** | 翻阅上一张（`UP`）/ 下一张（`DOWN`）专辑（停顿 2 秒或轻点选中） |
| **竖屏 `UP` / `DOWN` 短按** | 切换上一首（`UP`）/ 下一首（`DOWN`） |
| **`AI` 短按** | 手动触发一次全屏 4 阶灰度精刷（清除残影） |
| **`AI` 长按 2 秒** | 进入深度休眠（再按 `AI` 键唤醒）；电池供电下横屏唱片架静置 5 分钟也会保留封面自动休眠，拿起或按 `AI` 键唤醒 |
| **`UP + DOWN` 同时长按 2 秒** | 重新进入 `PaperCrate-Setup` 配网热点 |

### MindReset 小纸 Pico / Read Pico（4.7 寸）

| 操作方式 | 对应功能 |
| --- | --- |
| **横放到桌面底座** | 无论 USB-C 朝上还是朝下均**自动正向翻转**，暂停播放并显示横屏 Cover Flow 唱片架 |
| **竖直拿起（三键在底部）** | 切换为竖屏 16 阶灰度正在播放视图，并自动开始 / 恢复播放（若刚预览了新专辑，竖起立刻开播） |
| **横屏左右滑动、`KEY1` / `KEY3` 短按** | 快刷翻阅上一张（`KEY1`）/ 下一张（`KEY3`）专辑，滑动方向按当前朝向自动适配（停顿 2 秒或轻点选中，并升级为 16 阶灰度精刷） |
| **竖屏左右滑动、`KEY1` / `KEY3` 短按** | 切换 **上一首**（`KEY1`）/ **下一首**（`KEY3`） |
| **竖屏轻点屏幕** | 点底部按键：**上一首 / 播放暂停 / 下一首**；点「接下来播放」中的一行：直接跳到该曲 |
| **`KEY2` 短按** | 竖屏：播放 / 暂停；横屏唱片架：手动触发一次全屏 16 阶灰度精刷（`GC16`） |
| **`KEY2` 长按 1.5 秒** | 重新进入 `PaperCrate-Setup` 配网热点 |
| **电源键短按** | 显示休眠提示并进入浅睡（**Mac 音乐继续播放不中断**），再按电源键唤醒；电池供电下横屏唱片架静置 5 分钟也会保留封面自动浅睡，拿起或按电源键唤醒 |

---

## 常见问题（FAQ）

<details>
<summary><strong>1. 设备搜不到家里 Wi-Fi，或一直连接失败？</strong></summary>

ESP32-S3 仅支持 **2.4 GHz Wi-Fi**，不支持纯 5 GHz 网络。若路由器开启了双频合一（2.4G/5G 同名），建议在路由器中为 2.4 GHz 单独设置 SSID，或确认设备填写的是 2.4 GHz 网络密码。
</details>

<details>
<summary><strong>2. 设备一直显示 <code>WAITING FOR MAC BRIDGE</code> 或底部出现 <code>OFFLINE</code>？</strong></summary>

- 确认 Mac 上的 `PaperCrate.app` 处于运行状态（菜单栏状态为「正常运行」）。
- 确认设备与 Mac 连接在**同一局域网**，且路由器未开启「AP 隔离 / 客户端隔离」。
- 若 Mac 重连 Wi-Fi 后局域网 IP 发生变化，请点击菜单栏 PaperCrate 图标，按面板上显示的连接地址核对 IP，必要时进入设备配网页面更新 Mac IP（或在路由器中为 Mac 绑定静态局域网 IP）。
- 检查 macOS「系统设置 → 网络 → 防火墙」是否放行了 PaperCrate / 本地端口 `8787`。
</details>

<details>
<summary><strong>3. 部分网易云 VIP / 版权歌曲无法在直接播放模式下发声？</strong></summary>

直接专辑播放模式通过本地网易云接口拉取音频流，受账号 VIP 权益与歌曲版权限制（部分版权受限曲目可能返回试听片段或无直链）。你可以直接在 Mac 上打开官方 **网易云音乐桌面端（`NeteaseMusic.app`）** 播放——PaperCrate 会自动切换至**桌面端镜像模式**，同步展示封面与歌名，并支持在墨水屏上切歌与暂停。
</details>

<details>
<summary><strong>4. 如何切换墨水屏与 Mac 应用的显示语言（中 / 英）？</strong></summary>

在菜单栏打开「设置… → 通用 → 语言（Mac 与墨水屏）」，或打开 Web 控制台（`http://127.0.0.1:8787`）右上角语言下拉菜单，即可实时切换 **简体中文 / English**，墨水屏界面会自动重新渲染。
</details>

<details>
<summary><strong>5. 以前使用命令行 <code>./mac-bridge/run.sh</code>，换成 <code>PaperCrate.app</code> 需要重新登录吗？</strong></summary>

不需要。首次启动 `PaperCrate.app` 时会自动检测并无损迁移旧版登录凭证，且不会删除源码目录中的 `.local/cookie.local.json`。详见 [`docs/macos-migration-guide.md`](docs/macos-migration-guide.md)。
</details>

---

## 开发者指南（架构、从源码构建与测试）

### 系统架构

```text
网易云音乐 ──▶ mac-bridge (macOS 伴侣端) ──▶ 2.4 GHz Wi-Fi ─┬─▶ reTerminal Sticky (ESP32-S3, IDF v6.0.2)
               ├─ PaperCrate.app (Swift 菜单栏)  HTTP v2 +  │   └─ LSM6DS3TR-C + GT911 + 3.97" gray4 (Cover Flow)
               ├─ ncm-api (:8788, Node)          WebSocket  └─▶ 小纸 Pico / Read Pico (ESP32-S3, IDF v6.1)
               ├─ FastAPI + mDNS (:8787)         多设备帧协议    └─ SC7A20H 纯加速计 + CST836U + 4.7" gray16 (Lumi LUT)
               ├─ Pillow 多配置渲染管线
               └─ afplay / media-control
```

> **双设备隔离原则**：Sticky（`firmware/`，ESP-IDF `v6.0.2`）与小纸 Pico（`firmware-read-pico/`，ESP-IDF `v6.1`）保持完全独立的工具链、锁定文件与构建产物，请勿混用 ESP-IDF 环境。

### 1. Mac Bridge 源码运行与打包

```bash
# 命令行开发模式（需 Python 3.10+ 与 Node.js）
cd mac-bridge
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
(cd ncm-api && npm install)
# 可选：brew install media-control
cd ..
./mac-bridge/run.sh

# 本地构建 PaperCrate.app 与 DMG（详见 docs/macos-build-guide.md）
bash mac-bridge/packaging/build_app.sh --arch arm64
bash mac-bridge/scripts/verify_bundle.sh mac-bridge/packaging/dist/arm64/PaperCrate.app arm64
bash mac-bridge/packaging/build_dmg.sh --arch arm64

# 发布：将 DMG 与校验文件输出到 downloads/，随后提交
bash mac-bridge/packaging/build_dmg.sh --arch arm64 --app mac-bridge/packaging/dist/arm64/PaperCrate.app --out-dir downloads
```

### 2. 从源码编译固件

```bash
# reTerminal Sticky（ESP-IDF v6.0.2）
source ~/.espressif/v6.0.2/esp-idf/export.sh
cd firmware
codecraft lock-project .
codecraft build-project .

# 小纸 Pico / Read Pico（ESP-IDF v6.1，独立环境）
source ~/.espressif/v6.1/esp-idf/export.sh
cd firmware-read-pico
codecraft lock-project . --toolchain
codecraft build-project .
```

### 3. 自动化测试

```bash
# Mac Bridge（Node / Python / Shell / Swift）
node --check mac-bridge/ncm-api/server.mjs
node --test mac-bridge/tests/test_ncm_api.mjs
bash -n mac-bridge/run.sh
(cd mac-bridge && PYTHONPATH=src .venv/bin/pytest -v tests/)
(cd mac-bridge/macos-app && swift run PaperCrateCoreTestRunner)

# Sticky Host C99 单元测试（姿态 FSM、JSON、省电策略、快刷抗残影策略、Wi-Fi 重连、点按分区、休眠画面）
STICKY_CORE=firmware/devices/reterminal-sticky/targets/examples/epd_hello/main/core
clang -std=c99 -Wall -Wextra -Werror -I"$STICKY_CORE" firmware/tests/test_posture_fsm.c "$STICKY_CORE/posture_fsm.c" -lm -o /tmp/test_posture_fsm && /tmp/test_posture_fsm
clang -std=c99 -Wall -Wextra -Werror -I"$STICKY_CORE" firmware/tests/test_mini_json.c "$STICKY_CORE/mini_json.c" -o /tmp/test_mini_json && /tmp/test_mini_json
clang -std=c99 -Wall -Wextra -Werror -I"$STICKY_CORE" firmware/tests/test_power_policy.c "$STICKY_CORE/power_policy.c" -lm -o /tmp/test_sticky_power && /tmp/test_sticky_power
clang -std=c99 -Wall -Wextra -Werror -I"$STICKY_CORE" firmware/tests/test_epd_refresh_policy.c "$STICKY_CORE/epd_refresh_policy.c" -o /tmp/test_sticky_refresh && /tmp/test_sticky_refresh
clang -std=c99 -Wall -Wextra -Werror -I"$STICKY_CORE" firmware/tests/test_wifi_recovery.c -o /tmp/test_wifi_recovery && /tmp/test_wifi_recovery
clang -std=c99 -Wall -Wextra -Werror -I"$STICKY_CORE" firmware/tests/test_now_playing_hit.c "$STICKY_CORE/now_playing_hit.c" -o /tmp/test_now_playing_hit && /tmp/test_now_playing_hit
clang -std=c99 -Wall -Wextra -Werror \
  -Ifirmware/tests/stubs -Ifirmware/devices/reterminal-sticky/targets/bsp/include \
  -I"$STICKY_CORE/.." -I"$STICKY_CORE/../ui" -I"$STICKY_CORE" \
  firmware/tests/test_epd_canvas_sleep.c "$STICKY_CORE/../ui/epd_canvas.c" "$STICKY_CORE/epd_refresh_policy.c" \
  -o /tmp/test_epd_canvas_sleep && /tmp/test_epd_canvas_sleep

# 小纸 Pico Host C99 单元测试（纯加速计姿态 FSM、1bpp/180° 旋转、JSON、省电策略、Wi-Fi 重连、点按分区、Lumi EPDW 波形）
PICO_TARGET=firmware-read-pico/devices/read-pico/targets
PICO_EX="$PICO_TARGET/examples/epd_hello"
PICO_CORE="$PICO_EX/main/core"
clang -std=c99 -Wall -Wextra -Werror -I"$PICO_CORE" firmware-read-pico/tests/test_posture_fsm_accel.c "$PICO_CORE/posture_fsm.c" -lm -o /tmp/test_pico_posture && /tmp/test_pico_posture
clang -std=c99 -Wall -Wextra -Werror -I"$PICO_CORE" firmware-read-pico/tests/test_mono_expand.c "$PICO_CORE/mono_expand.c" -o /tmp/test_pico_mono && /tmp/test_pico_mono
clang -std=c99 -Wall -Wextra -Werror -I"$PICO_CORE" firmware-read-pico/tests/test_mini_json.c "$PICO_CORE/mini_json.c" -o /tmp/test_pico_json && /tmp/test_pico_json
clang -std=c99 -Wall -Wextra -Werror -I"$PICO_CORE" firmware-read-pico/tests/test_pico_power_policy.c "$PICO_CORE/pico_power_policy.c" "$PICO_CORE/posture_fsm.c" -lm -o /tmp/test_pico_power && /tmp/test_pico_power
clang -std=c99 -Wall -Wextra -Werror -I"$PICO_CORE" firmware-read-pico/tests/test_wifi_recovery.c -o /tmp/test_pico_wifi_recovery && /tmp/test_pico_wifi_recovery
clang -std=c99 -Wall -Wextra -Werror -I"$PICO_CORE" firmware-read-pico/tests/test_now_playing_hit.c "$PICO_CORE/now_playing_hit.c" -o /tmp/test_pico_np && /tmp/test_pico_np
clang -std=c99 -Wall -Wextra -Werror \
  -I"$PICO_TARGET/bsp/include" -I"$PICO_EX/components/e0470_epaper_waveform/include" \
  -I"$PICO_EX/components/e0470_epaper_waveform/waveforms" \
  -I"$PICO_EX/components/epdiy/include" -I"$PICO_EX/components/epdiy/src" \
  firmware-read-pico/tests/test_e0470_waveform.c "$PICO_TARGET/bsp/src/bsp_epd_policy.c" \
  "$PICO_EX/components/e0470_epaper_waveform/e0470_epaper_waveform.c" \
  "$PICO_EX/components/e0470_epaper_waveform/e0470_epdw_pkg.c" \
  -o /tmp/test_e0470_waveform && /tmp/test_e0470_waveform
```

---

## 目录结构与技术文档

```text
PaperCrate/
├── firmware/           # reTerminal Sticky 固件（ESP-IDF v6.0.2，快刷抗残影策略、六轴姿态 FSM、省电状态机）
├── firmware-read-pico/ # 小纸 Pico 固件（ESP-IDF v6.1，出厂 VCOM 保护、SC7A20H 纯加速计 FSM、Lumi 波形与 gray16）
├── mac-bridge/         # macOS 伴侣端（Swift 菜单栏应用、FastAPI 桥接服务、多设备 Pillow 渲染器、ncm-api）
├── protocol/           # PaperCrate Wi-Fi 协议 v2 规范（spec.md）
└── docs/               # 需求规格、省电方案、macOS 构建/发布指南、各阶段验收报告与视觉素材
```

<details>
<summary><strong>展开查看全部技术文档索引</strong></summary>

- **协议与需求**：[`protocol/spec.md`](protocol/spec.md) · [`docs/requirements.md`](docs/requirements.md) · [`docs/read-pico-requirements.md`](docs/read-pico-requirements.md)
- **低功耗与硬件验收**：[`docs/power-optimization-plan.md`](docs/power-optimization-plan.md) · [`docs/read-pico-acceptance-report.md`](docs/read-pico-acceptance-report.md) · [`docs/m4-acceptance-report.md`](docs/m4-acceptance-report.md) · [`docs/m0-hw-poc-report.md`](docs/m0-hw-poc-report.md) · [`docs/m0-poc-report.md`](docs/m0-poc-report.md)
- **macOS 应用文档**：[`docs/macos-app-product-design.md`](docs/macos-app-product-design.md) · [`docs/macos-app-architecture.md`](docs/macos-app-architecture.md) · [`docs/macos-compatibility-matrix.md`](docs/macos-compatibility-matrix.md) · [`docs/macos-build-guide.md`](docs/macos-build-guide.md) · [`docs/macos-release-guide.md`](docs/macos-release-guide.md) · [`docs/macos-test-report.md`](docs/macos-test-report.md) · [`docs/macos-migration-guide.md`](docs/macos-migration-guide.md)

</details>

---

## 许可证

PaperCrate 自有代码采用 [Apache License 2.0](LICENSE) 发布。保留许可证与版权声明的前提下，你可以使用、修改和再分发，包括商业用途。

第三方内容仍适用各自的条款，包括小纸 Pico 固件中的 LGPL-3.0 `epdiy` 驱动，以及不在 Apache-2.0 授权范围内的 Lumi 波形数据。再分发前请先阅读 [`NOTICE`](NOTICE)。

---

## 致谢与声明

- 感谢开源生态项目：ESP-IDF、epdiy、FastAPI、Pillow、python-zeroconf、`@neteasecloudmusicapienhanced/api`、`media-control` 以及社区硬件参考驱动（完整第三方开源许可声明见 [`mac-bridge/packaging/THIRD_PARTY_LICENSES.txt`](mac-bridge/packaging/THIRD_PARTY_LICENSES.txt)）。
- **免责声明**：PaperCrate 为独立开源社区项目，与网易云音乐、Seeed Studio、MindReset 无官方隶属或商业合作关系。本项目的许可证不包含网易云音乐服务、音乐内容或专辑封面的使用权；商用时请自行取得所需授权。
