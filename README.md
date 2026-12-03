# PaperCrate

An e-ink desktop music frame and personal record shelf for **Seeed Studio reTerminal Sticky**, synced over Wi-Fi with **NetEase Cloud Music** on macOS.

## Features

- **Posture-Driven Playback**:
  - **Landscape (wooden stand)** -> Auto-play selected album (`ALBUM STREAM`) or resume NetEase mirror.
  - **Portrait** -> Pause playback and switch to crisp `480×800` vertical layout.
  - **Flat (face up)** -> Hold current playback state without unintended switches.
- **Physical Browsing & 2-Second Dwell Confirm**:
  - Swipe horizontally on the `GT911` touch panel or gently tilt-and-return the stand (`LSM6DS3TR-C`) to flip through **「私人唱片架」** (`/album/sublist`) and **「近期聆听」** (`/record/recent/album`).
  - Fast 1-bit preview while browsing -> upgrades automatically to full 4-level grayscale (`gray4`) and plays after settling for 2 seconds (or tap immediately to confirm).
- **Dual-Mode Playback Engine**:
  - **`ALBUM STREAM`**: Plays complete album tracks sequentially on Mac via `/usr/bin/afplay` using `@neteasecloudmusicapienhanced/api` (no fragile client UI scripting).
  - **`NETEASE SYNC`**: Automatically mirrors active playback from desktop `NeteaseMusic.app` via `media-control`.
- **Zero-Touch SoftAP Provisioning**:
  - Captive setup portal **`PaperCrate-Setup`** (`http://192.168.4.1`) with fast STA pre-scan and NVS persistence.

---

## Quick Start

### 1. Start the Mac Companion Service

```bash
cd /Users/zhanghuilong/.gemini/antigravity/scratch/PaperCrate
./mac-bridge/run.sh
```

- Open the printed local console URL (`http://127.0.0.1:8787`) in a browser.
- Click **「网易云扫码登录」** and scan the QR code with your NetEase Cloud Music mobile app (cookies stay strictly local in gitignored `.local/cookie.local.json`).

### 2. Provision reTerminal Sticky (First Run)

1. Power on Sticky via USB-C (or hold `UP` during boot / hold `UP + DOWN` for 2 s to reopen setup anytime).
2. Connect your phone or laptop to the **`PaperCrate-Setup`** Wi-Fi AP and open `http://192.168.4.1`.
3. Select/enter your **2.4 GHz Wi-Fi** SSID & password and the **Mac LAN IP** printed by `run.sh` (port `8787`), then save.

### 3. Daily Controls

| Input | Action |
| --- | --- |
| **Place Horizontally** | Switch to `800×480` landscape and play/resume album |
| **Stand Vertically** | Pause playback and switch to `480×800` portrait |
| **Lay Flat (`\|az\| > 0.88g`)** | Hold current playback state |
| **Touch Swipe Left / Right** | Preview next / previous album (`1-bit` fast refresh), auto-play after 2 s |
| **Touch Tap** | Immediately confirm pending album preview |
| **Gentle Tilt & Return** | Next / previous album (`22°..52°` pulse in landscape) |
| **UP / DOWN Short Press** | Toggle between **「私人唱片架」** and **「近期聆听」** |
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

# Flash over USB serial (do not use erase-flash)
cd devices/reterminal-sticky/targets/examples/epd_hello
idf.py -p /dev/cu.usbmodem<SERIAL> flash
```

### Host & Mac Bridge Tests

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
- [x] **M2**: Mac background bridge service (`media-control`, `/album/sublist`, `/record/recent/album`, cover dithering/gray4, WS/HTTP + mDNS)
- [x] **M3**: End-to-end Wi-Fi provisioning (`PaperCrate-Setup`), PSRAM cover cache, landscape/portrait UI & dwell auto-play
- [x] **M4**: Live on-device tuning, crisp e-ink typography/dithering, async playback fixes, and `v1.0.0` release acceptance
