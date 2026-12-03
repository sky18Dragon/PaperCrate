# PaperCrate Requirements Specification

## 1. Hardware Target & Constraints

- **Board**: Seeed Studio reTerminal Sticky (`esp-idf/reterminal-sticky`, ESP-IDF `v6.0.2`).
- **Compute & Memory**: ESP32-S3 (240 MHz), 8 MB Octal PSRAM (80 MHz), Winbond 32 MB physical QSPI Flash (`sdkconfig.defaults` configures 16 MB address window, verified compatible in M0).
- **Power Rail**: Boot sequence MUST drive `GPIO45` (HOLD) and `GPIO46` (LOCK) HIGH immediately; primary operation is USB-C powered always-on desktop mode (`GPIO9` detects external power), retaining battery fallback (750 mAh + BQ27220 at `I2C1 0x55`) and AI-key (`GPIO4`) 2-second hold deep sleep.
- **Display (3.97" EPD)**:
  - Native 800×480 (landscape) / BSP logical 480×800 (portrait), 235 ppi.
  - M0 confirmed panel controller is **SSD1677** (`cmd 0x70 -> 0x00`), compatible with `bsp_epd.c`.
  - M0 measured refresh timings: `bsp_epd_update_gray4()` = **1393–1400 ms** (4 levels, 2 bpp, 96 KB/frame); `bsp_epd_update(..., true)` mono full = **1793 ms**; `bsp_epd_update(..., false)` mono fast = **859 ms** (48 KB/frame).
  - Verified orientation mapping: Portrait `bsp_x = px, bsp_y = py`; Landscape (buttons top, USB-C right) `bsp_x = 479 - ly, bsp_y = lx`.
- **Touch (GT911 on `I2C0`)**: `SDA=3, SCL=2, INT=21, RST=41, EN=42`, verified at `0x5D` (`ProductID='911\0'`). Digitizer Y-axis counts from bottom and is flipped in software. Swipe threshold: `|dx| >= 120` logical px and `|dx| > 2 * |dy|`.
- **IMU (LSM6DS3TR-C on shared `I2C1`)**: `SDA=1, SCL=0, INT=7`, verified at `0x6A` (`WHO_AM_I=0x6A`, shared with SHT40 `0x44`, PCF8563 `0x51`, BQ27220 `0x55`). Wooden-stand resting landscape reading measured at `(-0.942, 0.087, 0.398)g` (~23° recline).
- **Buttons**: `GPIO4` (AI/OK/Power), `GPIO5` (Up), `GPIO6` (Down), active low.

## 2. Functional Requirements

### 2.1 Posture & Playback Control
- **Flat Guard (`|az| > 0.88g`)**: Hold current playback state; ignore posture switches and tilt pulses.
- **In-Plane Gravity Angle (`atan2(|ay|, |ax|)`) with Hysteresis**:
  - **Landscape (Play)**: `phi <= 25°` (hysteresis exit `> 35°`), stable 800 ms with `|gyro| < 35 dps` → sends explicit `PLAY`.
  - **Portrait (Pause)**: `phi >= 65°` (hysteresis exit `< 55°`), stable 800 ms with `|gyro| < 35 dps` → sends explicit `PAUSE`.
- **Cooldown & Anti-Trigger**: 1500 ms cooldown after posture transition; physical tilt-and-return pulse (22°–52° for 120–900 ms, cancelled if `>= 52°`, 1200 ms cooldown) active only in stable `LANDSCAPE`.

### 2.2 Shelf, Browsing & Dual-Mode Option B Playback
- **Dual-Mode Playback Engine (Mac Bridge)**:
  - **Mode 1 (`album_player`)**: Mac bridge fetches full-album track streams via `@neteasecloudmusicapienhanced/api` (after one-time QR login; cookies kept local) and plays sequentially via macOS `afplay` with zero client UI fragility.
  - **Mode 2 (`netease_mirror`)**: When the user plays audio in `NeteaseMusic.app`, `media-control` automatically takes over metadata/artwork sync and `play`/`pause`/`next`/`prev` control.
- **Shelves**: Primary `"crate"` (`/album/sublist`) and secondary `"recent"` (`/record/recent/album`).
- **2-second Dwell Auto-Play**: Flipping via horizontal swipe or tilt updates preview with fast 1-bit refresh (~859 ms); settling 2.0 s (or tapping/OK) commits `select_album` and upgrades to 4-level grayscale (~1400 ms).

### 2.3 Display & Refresh Strategy
- **Browsing**: Pre-rendered 1-bit Floyd-Steinberg dithered covers pushed via `bsp_epd_update(..., false)` for fast, flash-free transitions.
- **Settled Playback / Portrait Idle**: Upgraded to 4-level grayscale (`bsp_epd_update_gray4`) after playback stabilizes (≥ 2 s).
- **Mac-Side Rendering**: Mac bridge performs image fetch, cropping, contrast enhancement, font rendering/rasterization, and produces ready-to-blit 1-bit (48 KB) & gray4 (96 KB) payloads cached in Sticky's 8 MB PSRAM.

## 3. Critical M0 Verification Items
1. Mac-side Now Playing metadata, artwork, and explicit `play`/`pause` control via `media-control` on macOS 27 + NetEase Cloud Music v3.1.14.
2. Full-album playback trigger via `orpheus://album/<id>` (direct playback vs page navigation requiring macOS Accessibility fallback).
3. Local `@neteasecloudmusicapienhanced/api` readiness for `/album`, `/login/qr/*`, `/album/sublist`, `/record/recent/album` and 4-level/1-bit cover preview quality.
4. (Awaiting USB device) Actual panel controller ID (`0x70`: SSD1677 vs SSD2677), refresh timing, and IMU physical axis orientation.

---

## 4. Hardware Expansion

- For MindReset Read Pico (小纸 Pico, 4.7" 1216×684 16-gray EPD, ESP-IDF `v6.1`) requirements and hardware constraints, see [`docs/read-pico-requirements.md`](read-pico-requirements.md).
