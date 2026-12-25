<div align="center">
  <img src="docs/assets/papercrate-icon.png" alt="PaperCrate" width="128" />
  <h1>PaperCrate</h1>
  <p><strong>Turn your NetEase Cloud Music collection into a tactile e-ink record shelf and desktop CD player</strong></p>
  <p>
    <strong>English</strong> | <a href="README.zh_CN.md">简体中文</a>
  </p>
  <p>
    <img src="https://img.shields.io/badge/macOS-13.0%2B%20(Apple%20Silicon%20%26%20Intel)-111111?style=flat-square&logo=apple" alt="macOS 13.0+" />
    <img src="https://img.shields.io/badge/Hardware-reTerminal%20Sticky%20%7C%20Read%20Pico-222222?style=flat-square" alt="Supported Hardware" />
    <img src="https://img.shields.io/badge/Platform-ESP32--S3%20%7C%20Wi--Fi-333333?style=flat-square" alt="ESP32-S3" />
    <img src="https://img.shields.io/badge/UI-English%20%2F%20简体中文-444444?style=flat-square" alt="Bilingual UI" />
  </p>
</div>

**PaperCrate** is a Wi-Fi e-ink desktop music frame and personal record shelf for **Seeed Studio reTerminal Sticky** (`3.97"` 4-level grayscale) and **MindReset Read Pico (`小纸 Pico`)** (`4.7"` 16-level grayscale), powered by a native macOS menu bar companion app synced with **NetEase Cloud Music**.

PaperCrate separates album browsing from active listening through physical posture:

- **Place Horizontally (Record Shelf View)**: Pauses playback so you can flip through your saved albums as if standing at a record shelf.
- **Stand Vertically (Now Playing View)**: Automatically plays or resumes the selected album, like holding the CD you are listening to; swipe or tap to change tracks.

---

## Download

| For | File |
| --- | --- |
| **Mac app** (Apple Silicon, macOS 13.0+) | [`PaperCrate-macOS-arm64.dmg`](https://github.com/sky18Dragon/PaperCrate/raw/main/downloads/PaperCrate-macOS-arm64.dmg) |
| **reTerminal Sticky firmware** | [`PaperCrate-reTerminal-Sticky-ESP32S3-merged.bin`](https://github.com/sky18Dragon/PaperCrate/releases/latest/download/PaperCrate-reTerminal-Sticky-ESP32S3-merged.bin) |
| **Read Pico (`小纸 Pico`) firmware** | [`PaperCrate-Read-Pico-ESP32S3-merged.bin`](https://github.com/sky18Dragon/PaperCrate/releases/latest/download/PaperCrate-Read-Pico-ESP32S3-merged.bin) |

These links always point to the latest version. The Mac app is built locally and stored in [`downloads/`](downloads/) with its [checksum](downloads/PaperCrate-macOS-arm64.dmg.sha256); firmware checksums are in [`SHA256SUMS.txt`](https://github.com/sky18Dragon/PaperCrate/releases/latest/download/SHA256SUMS.txt). Older versions are on the [Releases](https://github.com/sky18Dragon/PaperCrate/releases) page. See [Quick Start](#quick-start-end-user-guide) for installation and flashing.

> The desktop-mirroring component in the prebuilt app requires macOS 27 or later; direct album playback works on earlier versions. There is no prebuilt app for Intel Macs yet, so please [build from source](#1-mac-bridge-source-dev--app-packaging).

---

## Interface Preview

Rendered directly by PaperCrate's e-ink pipeline at native device resolution and grayscale depth:

<table>
  <tr>
    <th align="center" width="38%">reTerminal Sticky · Portrait (480×800 · gray4)<br/>3D CD Jewel Case · Now Playing</th>
    <th align="center" width="62%">reTerminal Sticky · Landscape (800×480 · gray4)<br/>2.5D Cover Flow Record Shelf</th>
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
    <th align="center">Read Pico · Portrait (684×1216 · gray16)<br/>3D CD Jewel Case · Now Playing</th>
    <th align="center">Read Pico · Landscape (1216×684 · gray16)<br/>2.5D Cover Flow Record Shelf</th>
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

## Highlights

- **Intuitive Dual-Posture Interaction**: Stand vertically to play, place horizontally to pause and browse, lay flat on your desk to hold state without accidental triggers. Read Pico also auto-flips 180° in landscape whether USB-C faces up or down.
- **Tactile Physical-Media Visuals**:
  - **2.5D Cover Flow Shelf (Landscape)**: On both devices, a center sleeve flanked by recessed perspective wings with floor reflections, above the album name and artist.
  - **3D CD Jewel Case (Portrait)**: Ribbed tray spine, clasp tabs, and contact shadows, with the track title, album progress bar, an Up Next list (next 3 tracks), and on-screen playback controls in crisp anti-blur e-ink typography.
- **Custom E-Ink Refresh & Anti-Ghosting Pipeline**:
  - **reTerminal Sticky**: Fast `1-bit` differential updates while browsing, periodic ghosting cleanup every 9 fast steps, automatic idle upgrade to 4-level grayscale (`gray4`), and a 16-slot PSRAM LRU cache.
  - **Read Pico**: Integrated Lumi 14-zone CRC32-verified EPDW waveform package, fast `MODE_DU` browsing with 2-second dwell (or tap) upgrade to `MODE_GC16` / `MODE_GL16` 16-level grayscale, strictly preserving factory VCOM from the CW32L010 PMU.
- **Native macOS Menu Bar Companion (`PaperCrate.app`)**:
  - Standalone `.dmg` for Apple Silicon (**macOS 13.0 Ventura+**) — no Python, Node.js, or Homebrew required.
  - Built-in NetEase QR sign-in for syncing your saved album collection (ships with 3 public fallback albums before sign-in so it works out of the box), plus **dual-mode playback**: direct full-album streaming via local `ncm-api` + `afplay`, and automatic mirroring of macOS `NeteaseMusic.app` via `media-control`.
  - Built-in local Web Console (`http://127.0.0.1:8787`) with live Sticky & Read Pico e-ink previews, clickable shelf playback, and device status.
- **Live Bilingual UI (`English` / `简体中文`)**: Switch language anytime from macOS Preferences or the Web Console — both the Mac companion and e-ink screens update immediately.
- **Smart Power Management & Offline Cover Retention**:
  - ESP-IDF DFS + Tickless Idle automatic light-sleep, battery-aware Wi-Fi `MAX_MODEM` + HTTP Keep-Alive + adaptive polling; Sticky powers down its gyroscope at rest and puts the SSD1677 panel into deep sleep after 5 s idle.
  - After 5 minutes idle on the landscape shelf on battery, both devices enter low-power sleep while **keeping the album cover on screen** (wake by picking up the device or pressing the wake key). When your Mac sleeps or disconnects, both devices preserve the last album cover with an unobtrusive bottom `OFFLINE` bar. Dropped Wi-Fi links reconnect in the background (1 s to 60 s backoff).

---

## Supported Hardware & Requirements

### Hardware Comparison

| Device | Display | Grayscale & Styling | Sensors & Controls | Firmware / SDK |
| --- | --- | --- | --- | --- |
| **Seeed Studio reTerminal Sticky** | `3.97"` SSD1677<br/>`480×800` | 4-level grayscale (`gray4`)<br/>Landscape Cover Flow + Portrait 3D CD Case | 6-axis IMU (posture), touch, `UP`/`DOWN`/`AI` buttons, `BQ27220` fuel gauge | [firmware/](firmware/)<br/>ESP-IDF `v6.0.2` |
| **MindReset Read Pico (`小纸 Pico`)** | `4.7"` E0470<br/>`1216×684` | 16-level grayscale (`gray16`)<br/>Landscape Cover Flow + Portrait 3D CD Case + Lumi 14-zone LUT | 3-axis accel (posture + 180° landscape auto-flip), touch + bezel `KEY1`/`KEY2`/`KEY3`, `CW32L010` PMU | [firmware-read-pico/](firmware-read-pico/)<br/>ESP-IDF `v6.1` |

### Requirements

- **Mac**: **macOS 13.0 Ventura or later** (Apple Silicon or Intel)
- **Wi-Fi**: Both Mac and e-ink frame on the same LAN with a **2.4 GHz Wi-Fi** network (ESP32-S3 supports 2.4 GHz only)
- **Music Account**: NetEase Cloud Music account for QR sign-in (optional — 3 public fallback albums work out of the box)

---

## Quick Start (End-User Guide)

### Step 1: Install & Sign In to `PaperCrate.app`

1. Download the app (Apple Silicon Macs): [`PaperCrate-macOS-arm64.dmg`](https://github.com/sky18Dragon/PaperCrate/raw/main/downloads/PaperCrate-macOS-arm64.dmg)
2. Open the `.dmg` and drag **`PaperCrate.app`** into **`/Applications`**.
3. Launch **`PaperCrate.app`** — the PaperCrate icon appears in your macOS menu bar and starts the background bridge automatically.
   > **First-launch note**: If you use a community/self-built `.dmg` that is ad-hoc signed without Apple notarization, macOS Gatekeeper may block the first launch. Go to **System Settings → Privacy & Security → Open Anyway**, or run `xattr -dr com.apple.quarantine /Applications/PaperCrate.app`.
4. Click the menu bar icon:
   - Choose **NetEase QR Sign-In** and scan with the NetEase Cloud Music mobile app to sync your personal record shelf.
   - The top of the panel shows your Mac's address (e.g. `http://192.168.1.10:8787`). You will need the IP part in Step 3.
   - Click **Open Console** (`http://127.0.0.1:8787`) anytime for live e-ink previews.

### Step 2: Flash Prebuilt Firmware to Your Device

Download the merged firmware binary for your device (no ESP-IDF toolchain required):

- **reTerminal Sticky**: [`PaperCrate-reTerminal-Sticky-ESP32S3-merged.bin`](https://github.com/sky18Dragon/PaperCrate/releases/latest/download/PaperCrate-reTerminal-Sticky-ESP32S3-merged.bin)
- **Read Pico (`小纸 Pico`)**: [`PaperCrate-Read-Pico-ESP32S3-merged.bin`](https://github.com/sky18Dragon/PaperCrate/releases/latest/download/PaperCrate-Read-Pico-ESP32S3-merged.bin)

Connect the device via USB-C and flash using either option:

- **Option A (Browser, zero install)**: Open [Espressif Web ESPtool](https://espressif.github.io/esptool-js/) in Chrome/Edge, connect to the USB serial port, set flash address **`0x0`**, select the `*-merged.bin` file, and click Program.
- **Option B (`esptool` CLI)**:
  ```bash
  # 1. Find the USB serial port
  ls /dev/cu.usbmodem*

  # 2. Flash merged firmware (replace PORT and filename; never run erase-flash)
  python3 -m esptool --chip esp32s3 -p /dev/cu.usbmodemXXXX -b 460800 \
    --before default-reset --after hard-reset write-flash 0x0 PaperCrate-*-ESP32S3-merged.bin
  ```

> **Important**: **Never run `erase-flash`** so factory device data and NVS configuration remain intact.

### Step 3: Connect Wi-Fi & Pair with Your Mac

1. On first boot without saved Wi-Fi, the device automatically displays `PAPERCRATE WIFI SETUP`.
   - To re-enter setup later:
     - **reTerminal Sticky**: Hold `UP` at boot, or hold **`UP + DOWN` for 2 s** anytime.
     - **Read Pico**: Hold bezel **`KEY2`** at boot, or hold **`KEY2` for 1.5 s** anytime.
2. Join the **`PaperCrate-Setup`** Wi-Fi hotspot from your phone or Mac and open **`http://192.168.4.1`**.
3. Select or enter your **2.4 GHz Wi-Fi** SSID & password and your **Mac's LAN IP** in the "Mac Bridge 局域网 IP" field (keep port `8787`), then save.
   - **Where to find the IP**: Click the PaperCrate icon in the Mac menu bar. The address is in the red box below. Enter only the IP, without `http://` or `:8787`. In this example that is `192.168.11.153`; use the one shown on your own Mac.

   <img src="docs/assets/guide-mac-address.jpg" alt="PaperCrate menu bar panel with the Mac address in a red box" width="360" />

4. Once rebooted, your frame connects automatically and renders your first record — lay it horizontally to browse, stand it up to play!

### Step 4: Add Albums to Your Shelf

The shelf shows the albums saved in your NetEase Cloud Music account, listed in the mobile app under **我的 → 收藏 → 专辑** (Me → Saved → Albums). It shows up to 30 albums. Liking a single song does not add its album.

| 1. Go from a song to its album | 2. Save the album |
| :---: | :---: |
| <img src="docs/assets/guide-song-to-album.jpg" alt="NetEase Cloud Music player with the More button circled" width="300" /> | <img src="docs/assets/guide-save-album.jpg" alt="NetEase Cloud Music album page with the save button circled" width="300" /> |
| On the player screen, tap **⋯** at the bottom right, then **专辑** (Album) | On the album page, tap the save button below the cover. A **✓** means it is saved |

After saving a new album, click the PaperCrate menu bar icon on your Mac, open **Settings… → Playback**, and click **Refresh Shelf**.

---

## Controls & Gestures

### reTerminal Sticky (`3.97"`)

| Input | Action |
| --- | --- |
| **Place Horizontally** | Pause playback and switch to the landscape 2.5D Cover Flow shelf |
| **Stand Vertically** | Switch to the portrait now-playing view and play / resume the selected album (an album just previewed on the shelf starts immediately) |
| **Lay Flat on Desk** | Hold current playback state without triggering posture actions |
| **Landscape Swipe Left / Right** | Fast-flip next / previous album in Cover Flow (2 s dwell or tap selects; stand it up to play) |
| **Portrait Swipe Left / Right** | Skip to **next / previous track** (also controls `NeteaseMusic.app` when mirroring) |
| **Portrait Tap** | Bottom controls: **previous / play-pause / next**; an Up Next row jumps straight to that track |
| **Landscape `UP` / `DOWN` Short Press** | Previous (`UP`) / next (`DOWN`) album (2 s dwell or tap selects) |
| **Portrait `UP` / `DOWN` Short Press** | Previous (`UP`) / next (`DOWN`) track |
| **`AI` Short Press** | Force a full 4-level grayscale refresh to clear any ghosting |
| **`AI` Hold 2 s** | Enter deep sleep (press `AI` to wake); also auto-sleeps after 5 min idle on the landscape shelf on battery while keeping the cover visible (wake via pickup or `AI`) |
| **`UP + DOWN` Hold 2 s** | Re-open `PaperCrate-Setup` Wi-Fi provisioning portal |

### MindReset Read Pico (`4.7"`)

| Input | Action |
| --- | --- |
| **Place Horizontally** | Auto-orient upright (USB-C top or bottom), pause playback, and show the landscape Cover Flow shelf |
| **Stand Vertically (`KEY1`–`KEY3` at bottom)** | Switch to the portrait 16-level grayscale now-playing view and play / resume (an album just previewed starts immediately) |
| **Landscape Swipe, `KEY1` / `KEY3` Short Press** | Fast-browse previous (`KEY1`) / next (`KEY3`) album; swipes adapt to the 180° flip (`MODE_DU` → 2 s dwell or tap selects and upgrades to `gray16`) |
| **Portrait Swipe, `KEY1` / `KEY3` Short Press** | Previous (`KEY1`) / next (`KEY3`) track |
| **Portrait Tap** | Bottom controls: **previous / play-pause / next**; an Up Next row jumps straight to that track |
| **`KEY2` Short Press** | Portrait: play / pause; landscape shelf: manual full 16-level grayscale (`MODE_GC16`) refresh |
| **`KEY2` Hold 1.5 s** | Re-open `PaperCrate-Setup` Wi-Fi provisioning portal |
| **Power Key Short Press** | Enter light sleep (**Mac playback continues uninterrupted**); press again to wake. Also auto-sleeps after 5 min idle on the landscape shelf on battery, preserving the cover (wake via pickup or power key) |

---

## FAQ & Troubleshooting

<details>
<summary><strong>1. The device cannot find my Wi-Fi or fails to connect</strong></summary>

ESP32-S3 only supports **2.4 GHz Wi-Fi** (not 5 GHz-only SSIDs). If your router uses band steering, make sure a 2.4 GHz SSID is available and check the password.
</details>

<details>
<summary><strong>2. The screen stays on <code>WAITING FOR MAC BRIDGE</code> or shows <code>OFFLINE</code></strong></summary>

- Confirm `PaperCrate.app` is running in your macOS menu bar (**Running**).
- Ensure your Mac and e-ink frame are on the **same local network** with router AP/client isolation disabled.
- If your Mac's LAN IP changed after reconnecting to Wi-Fi, check the address shown in the PaperCrate menu bar panel and update the IP via the device's Wi-Fi setup portal (assigning a DHCP reservation for your Mac avoids future IP changes).
- Check macOS **System Settings → Network → Firewall** to ensure incoming local connections on port `8787` are allowed.
</details>

<details>
<summary><strong>3. Some NetEase VIP or copyright-restricted songs don't play in direct mode</strong></summary>

Direct album playback streams tracks via the local NetEase API and is subject to your account's VIP/copyright availability. Whenever you play music in the official macOS **NetEase Cloud Music app (`NeteaseMusic.app`)**, PaperCrate automatically switches to **Desktop Mirror mode**, showing live album art & track metadata while forwarding play/pause/skip commands from the e-ink frame.
</details>

<details>
<summary><strong>4. How do I switch the UI language between English and Chinese?</strong></summary>

Open **Settings… → General → Language (Mac & E-Ink)** from the menu bar app, or use the language selector in the Web Console (`http://127.0.0.1:8787`). Both the Mac UI and rendered e-ink cards update immediately.
</details>

<details>
<summary><strong>5. Migrating from the CLI script (<code>./mac-bridge/run.sh</code>) to <code>PaperCrate.app</code></strong></summary>

`PaperCrate.app` automatically migrates existing credentials on first launch without deleting `.local/cookie.local.json`. See [`docs/macos-migration-guide.md`](docs/macos-migration-guide.md) for details.
</details>

---

## Developer Guide (Architecture, Build & Verification)

### System Architecture

```text
NetEase Cloud Music ──▶ mac-bridge (macOS) ──▶ 2.4 GHz Wi-Fi ─┬─▶ reTerminal Sticky (ESP32-S3, IDF v6.0.2)
                        ├─ PaperCrate.app (Swift) HTTP v2 +   │   └─ LSM6DS3TR-C + GT911 + 3.97" gray4 (Cover Flow)
                        ├─ ncm-api (:8788, Node)  WebSocket   └─▶ Read Pico / 小纸 Pico (ESP32-S3, IDF v6.1)
                        ├─ FastAPI + mDNS (:8787) profile frames  └─ SC7A20H accel-only + CST836U + 4.7" gray16 (Lumi LUT)
                        ├─ Pillow multi-profile renderer
                        └─ afplay / media-control
```

> **Device Isolation**: Sticky (`firmware/`, ESP-IDF `v6.0.2`) and Read Pico (`firmware-read-pico/`, ESP-IDF `v6.1`) maintain strictly separate toolchains, lockfiles, and build artifacts. Never mix their ESP-IDF environments.

### 1. Mac Bridge Source Dev & App Packaging

```bash
# CLI development mode (requires Python 3.10+ and Node.js)
cd mac-bridge
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
(cd ncm-api && npm install)
# Optional: brew install media-control
cd ..
./mac-bridge/run.sh

# Build PaperCrate.app & DMG locally (see docs/macos-build-guide.md)
bash mac-bridge/packaging/build_app.sh --arch arm64
bash mac-bridge/scripts/verify_bundle.sh mac-bridge/packaging/dist/arm64/PaperCrate.app arm64
bash mac-bridge/packaging/build_dmg.sh --arch arm64

# Publish: write the DMG and checksum into downloads/, then commit them
bash mac-bridge/packaging/build_dmg.sh --arch arm64 --app mac-bridge/packaging/dist/arm64/PaperCrate.app --out-dir downloads
```

### 2. Build Firmware from Source

```bash
# reTerminal Sticky (ESP-IDF v6.0.2)
source ~/.espressif/v6.0.2/esp-idf/export.sh
cd firmware
codecraft lock-project .
codecraft build-project .

# Read Pico / 小纸 Pico (ESP-IDF v6.1 — isolated environment)
source ~/.espressif/v6.1/esp-idf/export.sh
cd firmware-read-pico
codecraft lock-project . --toolchain
codecraft build-project .
```

### 3. Automated Test Suites

```bash
# Mac Bridge (Node / Python / Shell / Swift)
node --check mac-bridge/ncm-api/server.mjs
node --test mac-bridge/tests/test_ncm_api.mjs
bash -n mac-bridge/run.sh
(cd mac-bridge && PYTHONPATH=src .venv/bin/pytest -v tests/)
(cd mac-bridge/macos-app && swift run PaperCrateCoreTestRunner)

# Sticky Host C99 unit tests (posture FSM, JSON, power policy, fast-diff refresh policy, Wi-Fi recovery, tap zones, sleep screen)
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

# Read Pico Host C99 unit tests (accel-only posture FSM, mono/180° helpers, JSON, power policy, Wi-Fi recovery, tap zones, Lumi EPDW LUT)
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

## Repository Structure & Technical Docs

```text
PaperCrate/
├── firmware/           # reTerminal Sticky firmware (ESP-IDF v6.0.2, fast-refresh anti-ghosting policy, 6-axis FSM, power policy)
├── firmware-read-pico/ # Read Pico firmware (ESP-IDF v6.1, factory VCOM guard, SC7A20H accel-only FSM, Lumi LUT & gray16)
├── mac-bridge/         # macOS companion (Swift menu bar app, FastAPI bridge, multi-profile Pillow renderer, ncm-api)
├── protocol/           # PaperCrate Wi-Fi Protocol v2 specification (spec.md)
└── docs/               # Requirements, power optimization plan, macOS build/release guides, acceptance reports, assets
```

<details>
<summary><strong>Full Technical Documentation Index</strong></summary>

- **Protocol & Requirements**: [`protocol/spec.md`](protocol/spec.md) · [`docs/requirements.md`](docs/requirements.md) · [`docs/read-pico-requirements.md`](docs/read-pico-requirements.md)
- **Power & Hardware Acceptance**: [`docs/power-optimization-plan.md`](docs/power-optimization-plan.md) · [`docs/read-pico-acceptance-report.md`](docs/read-pico-acceptance-report.md) · [`docs/m4-acceptance-report.md`](docs/m4-acceptance-report.md) · [`docs/m0-hw-poc-report.md`](docs/m0-hw-poc-report.md) · [`docs/m0-poc-report.md`](docs/m0-poc-report.md)
- **macOS Companion Docs**: [`docs/macos-app-product-design.md`](docs/macos-app-product-design.md) · [`docs/macos-app-architecture.md`](docs/macos-app-architecture.md) · [`docs/macos-compatibility-matrix.md`](docs/macos-compatibility-matrix.md) · [`docs/macos-build-guide.md`](docs/macos-build-guide.md) · [`docs/macos-release-guide.md`](docs/macos-release-guide.md) · [`docs/macos-test-report.md`](docs/macos-test-report.md) · [`docs/macos-migration-guide.md`](docs/macos-migration-guide.md)

</details>

---

## License

PaperCrate's own code is released under the [Apache License 2.0](LICENSE). You may use, modify, and redistribute it, including commercially, as long as you keep the license and copyright notices.

Third-party material keeps its own terms, including the LGPL-3.0 `epdiy` driver and the Lumi waveform data in the Read Pico firmware, which Apache-2.0 does not cover. See [`NOTICE`](NOTICE) before redistributing.

---

## Credits & Disclaimer

- Built with open-source components including ESP-IDF, epdiy, FastAPI, Pillow, python-zeroconf, `@neteasecloudmusicapienhanced/api`, `media-control`, and community hardware drivers (full third-party notices in [`mac-bridge/packaging/THIRD_PARTY_LICENSES.txt`](mac-bridge/packaging/THIRD_PARTY_LICENSES.txt)).
- **Disclaimer**: PaperCrate is an independent open-source community project and is not affiliated with or endorsed by NetEase Cloud Music, Seeed Studio, or MindReset. Its license does not grant rights to NetEase Cloud Music services, music, or album artwork; commercial users must obtain any permissions they need.
