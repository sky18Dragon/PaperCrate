<div align="center">
  <img src="docs/assets/papercrate-icon.png" alt="PaperCrate" width="128" />
  <h1>PaperCrate</h1>
  <p><strong>English</strong> | <a href="README.zh_CN.md">简体中文</a></p>
</div>

An e-ink desktop music frame and personal record shelf for **Seeed Studio reTerminal Sticky** (`3.97" SSD1677`), synced over Wi-Fi with **NetEase Cloud Music** on macOS.

PaperCrate separates album browsing from active listening across two physical postures: hold Sticky vertically like a physical record sleeve to browse your collection and read release details, then set it horizontally onto your desk stand to play and swipe through tracks like a dedicated CD/DVD player.

---

## Product Design & Dual-Posture UI

Driven by the onboard 6-axis IMU (`LSM6DS3TR-C`), Sticky automatically adapts its layout and behavior between two dedicated views:

| Aspect | Portrait (`480×800`) · Album Sleeve | Landscape (`800×480`) · CD/DVD Player |
| --- | --- | --- |
| **Experience Metaphor** | Holding a physical vinyl/CD jacket | Album loaded into a desktop player |
| **Artwork** | Top full-bleed `480×480` 4-level grayscale cover | Left `400×400` 4-level grayscale cover |
| **Displayed Info** | Shelf index (`NO. 01 / 14`), release date (`YYYY.MM`), album title (1–2 lines), artist, release & track summary (`发行于 YYYY年M月 · 收录 N 首`) | `PLAYING` / `PAUSED` badge, track index (`01 / 10`), current track title (1–2 lines), artist, segmented track progress bar |
| **Bottom Bar** | `横置放入播放` + battery icon & `%` | `PAPERCRATE` + `USB` (on external power) + battery icon & `%` |

### Key Features

- **Personal Record Shelf (`私人唱片架`)**:
  - Syncs your saved albums from NetEase Cloud Music (`/album/sublist`) after QR sign-in.
  - Ships with 3 public fallback albums before sign-in so Sticky displays real album covers out of the box.
- **E-Ink Rendering & Display Pipeline**:
  - **Frameless Swiss-Grid Layout**: Full-bleed cover artwork framed by Sticky's physical bezel, with 2-line adaptive wrapping on long album and track titles.
  - **Dual-Threshold Anti-Blur Pipeline**: Quantizes foreground text on white to pure black (`v < 165`) and inverted badges/footer bars with an independent white-preserving threshold (`v > 105`), keeping `14–16 px` CJK and Latin glyphs crisp on `SSD1677`.
  - **Hybrid Fast/Fine Refresh & PSRAM Cache**: Browsing updates use `1-bit` Floyd-Steinberg fast frames (`48 KB`) and automatically upgrade to 4-level grayscale (`96 KB`) after settling for `2 s` (or upon touch tap), backed by a 16-slot PSRAM LRU cache on ESP32-S3.
  - **Native System Screens**: Renders `PAPERCRATE WIFI SETUP`, `CONNECTING WIFI...`, `WAITING FOR MAC BRIDGE`, and `PAPERCRATE SLEEPING` directly on-device in crisp `1-bit`.
- **Dual-Mode macOS Playback**:
  - **Direct Album Playback**: Fetches full album tracklists and audio streams via the local Node `@neteasecloudmusicapienhanced/api` service (`:8788`), caches audio under `.cache/audio/`, and plays tracks sequentially through macOS `/usr/bin/afplay`.
  - **NetEase Desktop Mirroring**: Automatically detects active playback in macOS `NeteaseMusic.app` via `media-control`, mirroring live metadata and cover art while forwarding play/pause/next/previous actions.
- **Local Web Console & LAN Discovery**:
  - FastAPI web console (`http://127.0.0.1:8787`) featuring QR login, shelf refresh, transport controls (`Prev` / `Play` / `Pause` / `Next`), clickable album list, and a live **Landscape / Portrait** 4-level grayscale preview.
  - Advertises `_papercrate._tcp.local.` via mDNS so Sticky can resolve the bridge automatically on the LAN.
- **SoftAP Provisioning & Power Management**:
  - Captive portal **`PaperCrate-Setup`** (`http://192.168.4.1`) with fast `2.4 GHz` Wi-Fi pre-scan and NVS persistence.
  - Polls the `BQ27220` fuel gauge and USB-C external-power status every `15 s`, dynamically toggles Wi-Fi power-save mode on battery vs USB, and supports deep sleep with `AI` button wake.

---

## System Architecture

```text
NetEase Cloud Music ──▶ mac-bridge (macOS) ──▶ 2.4 GHz Wi-Fi ──▶ reTerminal Sticky (ESP32-S3)
                        ├─ ncm-api (:8788)      HTTP JSON + WS +   ├─ LSM6DS3TR-C posture FSM
                        ├─ FastAPI + mDNS (:8787) 48 KB / 96 KB    ├─ GT911 touch swipe & tap
                        ├─ Pillow 1-bit/gray4   raw EPD frames     ├─ 16-slot PSRAM frame cache
                        └─ afplay / media-control                  └─ 3.97" SSD1677 EPD + BQ27220
```

---

## Quick Start

### 1. Install Dependencies & Start the Mac Bridge

One-time setup (macOS with Python 3 and Node.js installed):

```bash
cd PaperCrate/mac-bridge
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
(cd ncm-api && npm install)

# Optional: enable automatic mirroring for macOS NeteaseMusic.app
brew install media-control
```

Start the companion service:

```bash
cd PaperCrate
./mac-bridge/run.sh
```

- Open the local console URL printed in your terminal (`http://127.0.0.1:8787`) to inspect the live **Landscape / Portrait** preview.
- Click **「网易云扫码登录」** and scan the QR code with the NetEase Cloud Music mobile app (cookies are stored locally in gitignored `mac-bridge/.local/cookie.local.json`).

### 2. Provision reTerminal Sticky

1. Power on Sticky via USB-C (on first boot without saved Wi-Fi credentials, it enters setup automatically; you can also hold `UP` during boot or hold `UP + DOWN` for `2 s` anytime).
2. Connect your phone or Mac to the **`PaperCrate-Setup`** Wi-Fi AP and open `http://192.168.4.1`.
3. Select or enter your **2.4 GHz Wi-Fi** SSID & password and the **Mac LAN IP** printed by `run.sh` (port `8787`), then save.

### 3. Controls & Interactions

| Input | Action |
| --- | --- |
| **Place Horizontally (`phi <= 25°`, `800 ms`)** | Switch to `800×480` landscape player view and play/resume the selected album (immediately plays any pending portrait preview) |
| **Stand Vertically (`phi >= 65°`, `800 ms`)** | Pause playback and switch to `480×800` portrait album-sleeve view |
| **Lay Flat (`\|az\| > 0.88g`)** | Hold current playback state without triggering posture switches or tilt browsing |
| **Landscape Swipe Left / Right** | Skip to **next / previous track** in the current album (or in `NeteaseMusic.app` when mirroring) |
| **Landscape Gentle Tilt & Return (`22°..52°`)** | Browse next / previous album (`1-bit` fast preview), auto-playing and upgrading to 4-level grayscale after `2 s` dwell (or tap immediately) |
| **Portrait Swipe Left / Right** | Browse next / previous album (`1-bit` fast preview), settling into 4-level grayscale after `2 s` dwell (or tap to confirm / place horizontally to play immediately) |
| **`UP` / `DOWN` Short Press** | Browse previous (`UP`) / next (`DOWN`) album in either orientation (`1-bit` preview → `2 s` dwell or tap to confirm) |
| **Touch Tap** | Immediately confirm a pending album preview |
| **`AI` Short Press** | Force a full 4-level grayscale refresh of the current screen |
| **`AI` Hold 2 s** | Show sleep screen and enter deep sleep (press `AI` to wake) |
| **`UP` Held at Boot / `UP + DOWN` Hold 2 s** | Enter `PaperCrate-Setup` Wi-Fi provisioning portal |

---

## Development, Build & Verification

### Firmware (`esp-idf/reterminal-sticky`, ESP-IDF `v6.0.2`)

```bash
source ~/.espressif/v6.0.2/esp-idf/export.sh
cd firmware
codecraft lock-project .
codecraft build-project .

# Inspect connected USB serial ports and flash (do not use erase-flash)
ls /dev/cu.usbmodem*
PORT=/dev/cu.usbmodemXXXX
cd devices/reterminal-sticky/targets/examples/epd_hello
idf.py -B ../../../../../.codecraft/builds/reterminal-sticky/epd_hello -p "$PORT" flash
```

### Host C99 & Mac Bridge Tests

```bash
# Host C99 unit tests (posture FSM + minimal JSON parser)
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

# Mac Bridge syntax & pytest suite
node --check mac-bridge/ncm-api/server.mjs
bash -n mac-bridge/run.sh
cd mac-bridge && PYTHONPATH=src .venv/bin/pytest -v tests/
```

---

## Repository Structure & Documentation

```text
PaperCrate/
├── firmware/     # CodeCraft ESP-IDF v6.0.2 project (drivers, posture FSM, Wi-Fi/HTTP sync, EPD UI)
├── mac-bridge/   # FastAPI companion bridge, Pillow 1-bit/gray4 EPD renderer, ncm-api Node wrapper
├── protocol/     # HTTP/WebSocket JSON + 48 KB/96 KB frame specification (spec.md)
└── docs/         # Requirements, M0 PoCs, M4 acceptance report, and project visual assets
```

- Protocol contract: [`protocol/spec.md`](protocol/spec.md)
- Requirements specification: [`docs/requirements.md`](docs/requirements.md)
- M0 NetEase & Mac PoC: [`docs/m0-poc-report.md`](docs/m0-poc-report.md)
- M0 Hardware Calibration: [`docs/m0-hw-poc-report.md`](docs/m0-hw-poc-report.md)
- M4 Acceptance Report: [`docs/m4-acceptance-report.md`](docs/m4-acceptance-report.md)
