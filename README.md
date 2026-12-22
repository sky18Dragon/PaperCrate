<div align="center">
  <img src="docs/assets/papercrate-icon.png" alt="PaperCrate" width="128" />
  <h1>PaperCrate</h1>
  <p><strong>English</strong> | <a href="README.zh_CN.md">简体中文</a></p>
</div>

An e-ink desktop music frame and personal record shelf for **Seeed Studio reTerminal Sticky** (`3.97" SSD1677`, 4-level grayscale) and **MindReset Read Pico** (`小纸 Pico`, `4.7" E0470`, 16-level grayscale), synced over Wi-Fi with **NetEase Cloud Music** on macOS.

PaperCrate separates album browsing from active listening across two physical postures: hold the frame vertically like a physical record sleeve to browse your collection and read release details, then set it horizontally onto your desk stand to play and swipe through tracks like a dedicated CD/DVD player.

---

## Supported Hardware Profiles

| Device | Screen & Profile | Resolution & Format | SDK / Firmware Workspace | Motion / Controls |
| --- | --- | --- | --- | --- |
| **Seeed Studio reTerminal Sticky** | `3.97"` SSD1677 (`reterminal-sticky-v1`) | `480×800`, `mono` (`48 KB`) / `gray4` (`96 KB`) | [firmware/](firmware/) (`esp-idf/reterminal-sticky`, ESP-IDF `v6.0.2`) | 6-axis `LSM6DS3TR-C` (posture + tilt), `GT911` touch, `UP`/`DOWN`/`AI` buttons, `BQ27220` |
| **MindReset Read Pico (`小纸 Pico`)** | `4.7"` E0470 (`read-pico-v1`) | `1216×684`, `mono` (`104 KB`) / `gray16` (`416 KB`) | [firmware-read-pico/](firmware-read-pico/) (`esp-idf/read-pico`, ESP-IDF `v6.1`) | 3-axis `SC7A20H` (accel-only posture + 180° landscape auto-flip), `CST836U` touch + bezel `KEY1`/`KEY2`/`KEY3`, `CW32L010` PMU + factory VCOM |

---

## Product Design & Dual-Posture UI

Driven by the onboard 6-axis IMU (`LSM6DS3TR-C`), Sticky automatically adapts its layout and behavior between two dedicated views:

| Aspect | Landscape (`800×480`) · Cover Flow Record Shelf | Portrait (`480×800`) · Now Playing |
| --- | --- | --- |
| **Experience Metaphor** | Flipping through a shelf of records | Holding the CD you are listening to |
| **Artwork** | Centered `300×300` hero sleeve flanked by up to 2 perspective-tilted neighbours per side with floor reflections | 3D acrylic jewel case with a `276×276` booklet cover |
| **Displayed Info** | Album title and artist | Track title, artist — album, **Up Next** (next 2 tracks), album position bar (`Track 6` / `of 19`) |
| **Controls** | Swipe / tilt to browse | Glyph-only prev / play-pause / next row at the bottom edge (Apple HIG Now Playing); tap an Up Next row to jump to it |
| **Chrome** | No header or bottom bar; battery glyph (no percentage) in the top-right corner | No bottom bar; battery glyph (no percentage) in the top-right corner |

### Key Features

- **Personal Record Shelf (`私人唱片架`)**:
  - Syncs your saved albums from NetEase Cloud Music (`/album/sublist`) after QR sign-in.
  - Ships with 3 public fallback albums before sign-in so Sticky displays real album covers out of the box.
- **E-Ink Rendering & Display Pipeline**:
  - **Frameless Swiss-Grid Layout**: Full-bleed cover artwork framed by Sticky's physical bezel, with 2-line adaptive wrapping on long album and track titles.
  - **Dual-Threshold Anti-Blur Pipeline**: Quantizes foreground text on white to pure black (`v < 165`) and inverted badges/footer bars with an independent white-preserving threshold (`v > 105`), keeping `14–16 px` CJK and Latin glyphs crisp on `SSD1677`.
  - **Hybrid Fast/Fine Refresh & PSRAM Cache**: Browsing updates use `1-bit` Floyd-Steinberg fast frames (`48 KB`) and automatically upgrade to 4-level grayscale (`96 KB`) after settling for `2 s` (or upon touch tap), backed by a 16-slot PSRAM LRU cache on ESP32-S3.
  - **Native System Screens**: Renders `PAPERCRATE WIFI SETUP`, `CONNECTING WIFI...`, `WAITING FOR MAC BRIDGE`, `INCOMPATIBLE BRIDGE`, and `PAPERCRATE SLEEPING` directly on-device (plus album-preserving `OFFLINE` overlay on Read Pico).
- **Dual-Mode macOS Playback**:
  - **Direct Album Playback**: Fetches full album tracklists and audio streams via the local Node `@neteasecloudmusicapienhanced/api` service (`:8788`), caches audio under `.cache/audio/`, and plays tracks sequentially through macOS `/usr/bin/afplay`.
  - **NetEase Desktop Mirroring**: Automatically detects active playback in macOS `NeteaseMusic.app` via `media-control`, mirroring live metadata and cover art while forwarding play/pause/next/previous actions.
- **Local Web Console & LAN Discovery**:
  - FastAPI web console (`http://127.0.0.1:8787`) featuring QR login, shelf refresh, transport controls (`Prev` / `Play` / `Pause` / `Next`), clickable album list, and a live **Landscape / Portrait** 4-level grayscale preview.
  - The Mac advertises `_papercrate._tcp.local.` via mDNS. Sticky and Read Pico connect to the Mac address saved during Wi-Fi setup.
- **SoftAP Provisioning & Power Management**:
  - Captive portal **`PaperCrate-Setup`** (`http://192.168.4.1`) with fast `2.4 GHz` Wi-Fi pre-scan and NVS persistence.
  - Dropped Wi-Fi links reconnect in the background (`1 s` to `60 s` backoff); with saved credentials, an unused portal restarts after `5 min` to retry them.
  - Polls the `BQ27220` fuel gauge and USB-C external-power status every `15 s`, dynamically toggles Wi-Fi power-save mode on battery vs USB, and supports deep sleep with `AI` button wake.

---

## System Architecture

```text
NetEase Cloud Music ──▶ mac-bridge (macOS) ──▶ 2.4 GHz Wi-Fi ─┬─▶ reTerminal Sticky (ESP32-S3, IDF v6.0.2)
                        ├─ ncm-api (:8788)      HTTP v2 +     │   └─ LSM6DS3TR-C + GT911 + 3.97" gray4
                        ├─ FastAPI + mDNS (:8787) profile frames└─▶ Read Pico / 小纸 Pico (ESP32-S3, IDF v6.1)
                        ├─ Pillow mono/gray4/gray16               └─ SC7A20H accel-only + CST836U + 4.7" gray16
                        └─ afplay / media-control
```

---

## Quick Start

### 1. Install & Launch the PaperCrate Mac Companion App

1. Download **`PaperCrate-macOS-arm64.dmg`** (Apple Silicon) or **`PaperCrate-macOS-x86_64.dmg`** (Intel) from Releases (requires **macOS 13.0 Ventura or later**; no Python, Node.js, or Homebrew installation required).
2. Open the `.dmg` and drag **`PaperCrate.app`** into **`/Applications`**.
3. Double-click **`PaperCrate.app`** — the PaperCrate icon appears in your macOS menu bar and automatically starts the background bridge (`:8787`) and local NetEase API (`:8788`).
4. Click the menu bar icon:
   - Choose **「NetEase QR Sign-In」** to scan and sync your personal record shelf (`私人唱片架`).
   - Copy the displayed **LAN URL** (e.g. `http://192.168.x.x:8787`) into the device's Wi-Fi setup page.
   - Use **「Open Personal Shelf / Open Web Console」** (`http://127.0.0.1:8787/`) for live Landscape/Portrait e-ink preview and full shelf browsing.

> **Note on local self-built packages**: Development builds created locally without an Apple Developer ID certificate use ad-hoc signing (`--sign -`) and are not Apple-notarized. See [`docs/macos-release-guide.md`](docs/macos-release-guide.md) for Developer ID signing and notarization instructions.

### 2. Provision reTerminal Sticky

1. Power on Sticky via USB-C (on first boot without saved Wi-Fi credentials, it enters setup automatically; you can also hold `UP` during boot or hold `UP + DOWN` for `2 s` anytime).
2. Connect your phone or Mac to the **`PaperCrate-Setup`** Wi-Fi AP and open `http://192.168.4.1`.
3. Select or enter your **2.4 GHz Wi-Fi** SSID & password and the **Mac LAN IP** printed by `run.sh` (port `8787`), then save.

### 3. Controls & Interactions

| Input | Action |
| --- | --- |
| **Place Horizontally (`phi <= 25°`, `800 ms`)** | Pause playback and switch to the `800×480` Cover Flow record shelf |
| **Stand Vertically (`phi >= 65°`, `800 ms`)** | Switch to the `480×800` now-playing view and play/resume the selected album (immediately plays any pending shelf preview) |
| **Lay Flat (`\|az\| > 0.88g`)** | Hold current playback state without triggering posture switches or tilt browsing |
| **Landscape Swipe Left / Right** | Browse next / previous album on the shelf (`1-bit` fast preview), settling into 4-level grayscale after `2 s` dwell (or tap to confirm / stand vertically to play immediately) |
| **Landscape Gentle Tilt & Return (`22°..52°`)** | Browse next / previous album on the shelf, same as swiping |
| **Portrait Swipe Left / Right** | Skip to **next / previous track** in the current album (or in `NeteaseMusic.app` when mirroring) |
| **`UP` / `DOWN` Short Press** | Browse previous (`UP`) / next (`DOWN`) album in either orientation (`1-bit` preview → `2 s` dwell or tap to confirm) |
| **Touch Tap** | Immediately confirm a pending album preview; in portrait, tap prev / play-pause / next or an **Up Next** row |
| **`AI` Short Press** | Force a full 4-level grayscale refresh of the current screen |
| **`AI` Hold 2 s** | Show sleep screen and enter deep sleep (press `AI` to wake) |
| **`UP` Held at Boot / `UP + DOWN` Hold 2 s** | Enter `PaperCrate-Setup` Wi-Fi provisioning portal |

### 4. Provision & Controls — Read Pico (`小纸 Pico`)

1. Power on Read Pico (first boot without saved Wi-Fi enters `PaperCrate-Setup` automatically; anytime later, hold capacitive bezel **`KEY2` for `1.5 s`** or hold **`KEY2` during boot**).
2. Connect to **`PaperCrate-Setup`**, open `http://192.168.4.1`, and enter your **2.4 GHz Wi-Fi** credentials + Mac LAN IP (`:8787`).

| Input | Action |
| --- | --- |
| **Place Horizontally (90° CW USB-C on top or 90° CCW USB-C on bottom, `800 ms`)** | Auto-orient upright (`1216×684`), pause playback, and show the Cover Flow record shelf (album title + artist, battery glyph top-right) |
| **Stand Vertically (`KEY1`/`KEY2`/`KEY3` at bottom, `800 ms`)** | Switch to the `684×1216` now-playing jewel case view and play/resume (a pending shelf preview is selected and played) |
| **Landscape Swipe Left / Right, `KEY3` / `KEY1`** | Browse next / previous album on the shelf (`mono` `MODE_DU` preview → `2 s` dwell or tap cues it in `gray16`) |
| **Portrait Swipe Left / Right, `KEY3` / `KEY1`** | Skip to next / previous track |
| **Portrait Tap** | Prev / play-pause / next row at the bottom edge, or an **Up Next** row to jump to that track |
| **`KEY2` Short Press** | Portrait: play / pause; landscape shelf: manual full `gray16` (`MODE_GC16`) refresh |
| **`KEY2` Hold `1.5 s` / Held at Boot** | Enter `PaperCrate-Setup` Wi-Fi provisioning portal |
| **PMU Power Key Short Press** | Show `PAPERCRATE SLEEPING` and enter light sleep (**Mac playback continues uninterrupted**); press power key again to wake |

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

### Firmware — Read Pico (`esp-idf/read-pico`, ESP-IDF `v6.1`)

Keep Read Pico's ESP-IDF `v6.1` environment isolated from Sticky's `v6.0.2`:

```bash
source ~/.espressif/v6.1/esp-idf/export.sh
cd firmware-read-pico
codecraft lock-project . --toolchain
codecraft build-project .

# Inspect connected USB serial ports and flash using built flash_args (do not use erase-flash)
ls /dev/cu.usbmodem*
PORT=/dev/cu.usbmodemXXXX
(cd .codecraft/builds/read-pico/epd_hello && \
  python -m esptool --chip esp32s3 -p "$PORT" -b 460800 --before default-reset --after hard-reset write-flash @flash_args)
```

### Host C99 & Mac Bridge Tests

```bash
# Sticky Host C99 unit tests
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

core=firmware/devices/reterminal-sticky/targets/examples/epd_hello/main/core
clang -std=c99 -Wall -Wextra -Werror -I"$core" firmware/tests/test_wifi_recovery.c \
  -o /tmp/test_wifi_recovery && /tmp/test_wifi_recovery

clang -std=c99 -Wall -Wextra -Werror \
  -Ifirmware/tests/stubs -Ifirmware/devices/reterminal-sticky/targets/bsp/include \
  -I"$core/.." -I"$core/../ui" -I"$core" \
  firmware/tests/test_epd_canvas_sleep.c "$core/../ui/epd_canvas.c" "$core/epd_refresh_policy.c" \
  -o /tmp/test_epd_canvas_sleep && /tmp/test_epd_canvas_sleep

clang -std=c99 -Wall -Wextra -Werror \
  -Ifirmware/devices/reterminal-sticky/targets/examples/epd_hello/main/core \
  firmware/tests/test_now_playing_hit.c \
  firmware/devices/reterminal-sticky/targets/examples/epd_hello/main/core/now_playing_hit.c \
  -o /tmp/test_now_playing_hit && /tmp/test_now_playing_hit

# Read Pico Host C99 unit tests (accel-only posture FSM, mono/gray16 180° helpers, mini_json)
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

### Mac Bridge CLI Mode & Tests

For local source development without building `PaperCrate.app` (requires Python 3.10+ and Node.js):

```bash
cd PaperCrate/mac-bridge
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
(cd ncm-api && npm install)
# Optional: brew install media-control
cd ..
./mac-bridge/run.sh
```

Run tests and package verification:

```bash
# Mac Bridge syntax, Node.js, Python & Swift tests
node --check mac-bridge/ncm-api/server.mjs
node --test mac-bridge/tests/test_ncm_api.mjs
bash -n mac-bridge/run.sh
cd mac-bridge && PYTHONPATH=src .venv/bin/pytest -v tests/
cd mac-bridge/macos-app && swift run PaperCrateCoreTestRunner

# Build PaperCrate.app & DMG locally
bash mac-bridge/packaging/build_app.sh --arch arm64
bash mac-bridge/scripts/verify_bundle.sh mac-bridge/packaging/dist/arm64/PaperCrate.app arm64
bash mac-bridge/packaging/build_dmg.sh --arch arm64
```

---

## Repository Structure & Documentation

```text
PaperCrate/
├── firmware/           # Sticky ESP-IDF v6.0.2 project (drivers, 6-axis posture FSM, Wi-Fi/HTTP, EPD UI)
├── firmware-read-pico/ # Read Pico ESP-IDF v6.1 project (BSP/VCOM lifecycle, SC7A20H accel-only FSM, CST836U/PMU, gray16 UI)
├── mac-bridge/         # FastAPI companion bridge, multi-profile Pillow renderer, ncm-api Node wrapper, macOS App
├── protocol/           # Protocol v2 HTTP/WS + Sticky/Read Pico frame specification (spec.md)
└── docs/               # Requirements, acceptance reports, macOS guides, and project assets
```

- Protocol contract: [`protocol/spec.md`](protocol/spec.md)
- Requirements specification: [`docs/requirements.md`](docs/requirements.md) & [`docs/read-pico-requirements.md`](docs/read-pico-requirements.md)
- Read Pico Acceptance Report: [`docs/read-pico-acceptance-report.md`](docs/read-pico-acceptance-report.md)
- macOS App Product Design: [`docs/macos-app-product-design.md`](docs/macos-app-product-design.md)
- macOS App Architecture: [`docs/macos-app-architecture.md`](docs/macos-app-architecture.md)
- macOS Compatibility Matrix: [`docs/macos-compatibility-matrix.md`](docs/macos-compatibility-matrix.md)
- macOS Build Guide: [`docs/macos-build-guide.md`](docs/macos-build-guide.md)
- macOS Release & Notarization Guide: [`docs/macos-release-guide.md`](docs/macos-release-guide.md)
- macOS Test & Performance Report: [`docs/macos-test-report.md`](docs/macos-test-report.md)
- macOS Migration Guide: [`docs/macos-migration-guide.md`](docs/macos-migration-guide.md)
- M0 NetEase & Mac PoC: [`docs/m0-poc-report.md`](docs/m0-poc-report.md)
- M0 Hardware Calibration: [`docs/m0-hw-poc-report.md`](docs/m0-hw-poc-report.md)
- M4 Acceptance Report: [`docs/m4-acceptance-report.md`](docs/m4-acceptance-report.md)
