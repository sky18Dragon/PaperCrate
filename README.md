<div align="center">
  <img src="docs/assets/papercrate-icon.png" alt="PaperCrate" width="128" />
  <h1>PaperCrate</h1>
  <p><strong>English</strong> | <a href="README.zh_CN.md">简体中文</a></p>
</div>

An e-ink desktop music frame and personal record shelf for **Seeed Studio reTerminal Sticky** (`3.97" SSD1677`), synced over Wi-Fi with **NetEase Cloud Music** on macOS.

PaperCrate brings back the tactile ritual of physical records: pick up an album sleeve to admire the cover and release details vertically, then slot it horizontally onto your desk stand to play and swipe through tracks like a dedicated CD/DVD player.

---

## Product Design & Dual-Posture UI

Driven by the onboard 6-axis IMU (`LSM6DS3TR-C`), Sticky separates **album browsing** from **music playback** across two focused orientations:

| Aspect | Portrait (`480×800`) · Record Store Sleeve | Landscape (`800×480`) · CD/DVD Player |
| --- | --- | --- |
| **Experience Metaphor** | Holding a physical vinyl/CD jacket in a record store | Album loaded into a desktop player |
| **Artwork** | Top full-bleed `480×480` 4-level grayscale cover | Left `400×400` 4-level grayscale cover |
| **Displayed Info** | Shelf index (`NO. 01 / 14`), release date (`2000.11`), album title, artist, release & track summary | `PLAYING` / `PAUSED` badge, track index (`01 / 10`), song title, artist, track progress scale |
| **Deliberately Omitted** | No playback status, no track title, no progress bar | No album name, no release date, no shelf clutter |
| **Footer Bar** | `横置放入播放` + battery `%` | `PAPERCRATE` + `USB` / battery `%` |

### Key Features

- **Single Personal Record Shelf**: Focused solely on your saved albums (**「私人唱片架」** via `/album/sublist`) without "Recently Played" distraction.
- **E-Ink Typography & Rendering Craft**:
  - **Frameless Swiss-Grid Obi Layout**: Uses Sticky's physical bezel as the outer frame; 2-line adaptive wrapping prevents abrupt truncation on long titles.
  - **Dual-Threshold Anti-Blur Pipeline**: Pure-black (`v < 165`) foreground text on paper white + white-preserving threshold (`v > 105`) on inverted footer bars and badges, keeping `14–16 px` CJK/Latin glyphs crisp on SSD1677.
  - **Hybrid Fast/Gray4 Refresh**: `1-bit` Floyd-Steinberg fast refresh (`~859 ms`) while flipping sleeves, upgrading automatically to 4-level grayscale (`~1.2–1.4 s`) after settling for 2 seconds.
- **Dual-Mode Mac Playback Engine**:
  - **`ALBUM STREAM`**: Plays complete album tracks sequentially on Mac via `/usr/bin/afplay` using `@neteasecloudmusicapienhanced/api` (no fragile client UI scripting).
  - **`NETEASE SYNC`**: Automatically mirrors active playback from desktop `NeteaseMusic.app` via `media-control`.
- **Zero-Touch SoftAP Provisioning**:
  - Captive portal **`PaperCrate-Setup`** (`http://192.168.4.1`) with fast STA pre-scan and NVS persistence.

---

## System Architecture

```text
NetEase Cloud Music ──▶ mac-bridge (macOS) ──▶ 2.4 GHz Wi-Fi ──▶ reTerminal Sticky (ESP32-S3)
                        ├─ ncm-api (:8788)      HTTP JSON +       ├─ LSM6DS3TR-C posture FSM
                        ├─ FastAPI (:8787)      48 KB / 96 KB     ├─ GT911 touch swipe & tap
                        ├─ Pillow EPD renderer  raw EPD frames    ├─ 8 MB PSRAM frame cache
                        └─ afplay / media-control                 └─ 3.97" SSD1677 EPD + BQ27220
```

---

## Quick Start

### 1. Start the Mac Companion Service

```bash
cd PaperCrate
./mac-bridge/run.sh
```

- Open the printed local console URL (`http://127.0.0.1:8787`) in your browser (supports live **Landscape / Portrait** 4-gray preview).
- Click **「网易云扫码登录」** and scan the QR code with the NetEase Cloud Music mobile app (cookies stay strictly local in gitignored `.local/cookie.local.json`).

### 2. Provision reTerminal Sticky (First Run)

1. Power on Sticky via USB-C (or hold `UP` during boot / hold `UP + DOWN` for 2 s to reopen setup anytime).
2. Connect your phone or laptop to the **`PaperCrate-Setup`** Wi-Fi AP and open `http://192.168.4.1`.
3. Select/enter your **2.4 GHz Wi-Fi** SSID & password and the **Mac LAN IP** printed by `run.sh` (port `8787`), then save.

### 3. Daily Controls

| Input | Action |
| --- | --- |
| **Place Horizontally** | Switch to `800×480` CD player mode and play/resume selected album |
| **Stand Vertically** | Pause playback and switch to `480×800` album sleeve mode |
| **Lay Flat (`\|az\| > 0.88g`)** | Hold current playback state without unintended triggers |
| **Landscape Swipe Left / Right** | Skip to **next / previous track** in current album |
| **Portrait Swipe / Tilt / `UP` / `DOWN`** | Browse next / previous album (`1-bit` fast preview), confirm after 2 s (or rotate horizontal to play immediately) |
| **Touch Tap** | Immediately confirm pending album preview |
| **AI Short Press** | Force full 4-level grayscale screen refresh |
| **AI Hold 2 s** | Enter deep sleep (wake via button) |
| **UP + DOWN Hold 2 s** | Re-enter `PaperCrate-Setup` Wi-Fi portal |

---

## Development, Build & Verification

### Firmware (`esp-idf/reterminal-sticky`, ESP-IDF `v6.0.2`)

```bash
source ~/.espressif/v6.0.2/esp-idf/export.sh
cd firmware
codecraft lock-project .
codecraft build-project .

# Check connected USB serial port and flash (do not use erase-flash)
ls /dev/cu.usbmodem*
cd devices/reterminal-sticky/targets/examples/epd_hello
idf.py -B ../../../../../.codecraft/builds/reterminal-sticky/epd_hello -p /dev/cu.usbmodem<SERIAL> flash
```

### Host C99 & Mac Bridge Tests

```bash
# Host C99 tests (posture FSM + minimal JSON parser)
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
└── docs/         # Requirements, M0 PoCs, and M4 acceptance report
```

- Protocol contract: [`protocol/spec.md`](protocol/spec.md)
- Requirements specification: [`docs/requirements.md`](docs/requirements.md)
- M0 NetEase & Mac PoC: [`docs/m0-poc-report.md`](docs/m0-poc-report.md)
- M0 Hardware Calibration: [`docs/m0-hw-poc-report.md`](docs/m0-hw-poc-report.md)
- M4 Acceptance Report: [`docs/m4-acceptance-report.md`](docs/m4-acceptance-report.md)

## Roadmap

- [x] **M0**: Repo/branch initialization + Mac NetEase Music PoCs + Sticky hardware panel/IMU PoC
- [x] **M1**: Sticky drivers (power latch, GT911 touch, shared I2C1 IMU/BQ27220, dual-mode EPD) & posture state machine
- [x] **M2**: Mac background bridge service (`media-control`, `/album/sublist`, cover dithering/gray4, WS/HTTP + mDNS)
- [x] **M3**: End-to-end Wi-Fi provisioning (`PaperCrate-Setup`), PSRAM cover cache, landscape/portrait UI & dwell auto-play
- [x] **M4**: Live on-device tuning, async playback fixes, and `v1.0.0` release acceptance
- [x] **v1.1**: Record-Store / CD-Player UX redesign, single personal shelf, landscape swipe-to-skip-track, and dual-threshold crisp e-ink typography
