# PaperCrate Requirements Specification

## 1. Hardware Target & Constraints

- **Board**: Seeed Studio reTerminal Sticky (`esp-idf/reterminal-sticky`, ESP-IDF `v6.0.2`).
- **Compute & Memory**: ESP32-S3 (240 MHz), 8 MB Octal PSRAM (80 MHz), 16 MB flash address configuration in `sdkconfig.defaults` (32 MB physical per vendor spec; keep 16 MB until verified on hardware).
- **Power Rail**: Boot sequence MUST drive `GPIO45` (HOLD) and `GPIO46` (LOCK) HIGH immediately; primary operation is USB-C powered always-on desktop mode (`GPIO9` detects external power), retaining battery fallback (750 mAh + BQ27220 at `I2C1 0x55`) and AI-key (`GPIO4`) 2-second hold deep sleep.
- **Display (3.97" EPD)**:
  - Native 800×480 (landscape) / BSP logical 480×800 (portrait), 235 ppi.
  - Current BSP (`bsp_epd.c`) targets SSD1677; official Seeed demo probes `0x70` (`0x07` = SSD2677, else SSD1677). Hardware check required in M0/M1.
  - `bsp_epd_update_gray4()` is always a slow full refresh (4 levels, 2 bpp, 96 KB/frame) and forces the next mono update to be full.
  - `bsp_epd_update(frame, prev, false)` is a full-frame comparison fast 1-bit refresh (48 KB/frame), not an arbitrary-region partial API.
- **Touch (GT911 on `I2C0`)**: `SDA=3, SCL=2, INT=21, RST=41, EN=42`, addr `0x5D`/`0x14`. Digitizer Y-axis counts from bottom and must be flipped in software. Swipe threshold: `|dx| >= 120` logical px and `|dx| > 2 * |dy|`. Driver to be added in M1.
- **IMU (LSM6DS3TR-C on shared `I2C1`)**: `SDA=1, SCL=0, INT=7`, addr `0x6A` (shared with SHT40 `0x44`, PCF8563 `0x51`, BQ27220 `0x55`). Driver to be added in M1.
- **Buttons**: `GPIO4` (AI/OK/Power), `GPIO5` (Up), `GPIO6` (Down), active low.

## 2. Functional Requirements

### 2.1 Posture & Playback Control
- **Landscape (Play)**: Gravity vector dominated by long axis (`|ax| > 0.80g`, `|ay| < 0.35g`, stable for 700–1000 ms) sends explicit `PLAY` command (never toggle).
- **Portrait (Pause)**: Gravity vector dominated by short axis (`|ay| > 0.80g`, `|ax| < 0.35g`, stable for 700–1000 ms) sends explicit `PAUSE` command.
- **Flat (`|az| > 0.85g`)**: Hold current playback state; ignore posture switches.
- **Cooldown & Anti-Trigger**: 1.5 s cooldown after posture transition; angular velocity gating during handling.

### 2.2 Shelf & Browsing (Option B)
- **Primary Shelf ("私人唱片架")**: Synced from NetEase Cloud Music favorited albums (`/album/sublist`) via local Mac bridge after one-time QR login (cookies kept local, never committed).
- **Secondary Shelf ("近期聆听")**: Synced from NetEase Cloud Music recent albums (`/record/recent/album`).
- **Navigation**:
  - Horizontal touch swipe left/right switches album in the active shelf.
  - Physical tilt-and-return pulse (active only in stable landscape, 20°–40° impulse, 1.2 s cooldown, cancelled if angle exceeds 55° toward portrait) switches album.
  - Physical `Up` / `Down` buttons switch between "私人唱片架" and "近期聆听" (or step tracks).
  - **2-second dwell auto-play**: After flipping to an album, settling for 2.0 s (or tapping / pressing OK immediately) triggers Mac playback of that complete album.
  - `AI/OK` short press: Force 4-level grayscale full refresh; 2 s hold: enter deep sleep.

### 2.3 Display & Refresh Strategy
- **Browsing**: Pre-rendered 1-bit Floyd-Steinberg dithered covers pushed via `bsp_epd_update(..., false)` for fast, flash-free transitions.
- **Settled Playback / Portrait Idle**: Upgraded to 4-level grayscale (`bsp_epd_update_gray4`) after playback stabilizes (≥ 2 s).
- **Mac-Side Rendering**: Mac bridge performs image fetch, cropping, contrast enhancement, font rendering/rasterization, and produces ready-to-blit 1-bit (48 KB) & gray4 (96 KB) payloads cached in Sticky's 8 MB PSRAM.

## 3. Critical M0 Verification Items
1. Mac-side Now Playing metadata, artwork, and explicit `play`/`pause` control via `media-control` on macOS 27 + NetEase Cloud Music v3.1.14.
2. Full-album playback trigger via `orpheus://album/<id>` (direct playback vs page navigation requiring macOS Accessibility fallback).
3. Local `@neteasecloudmusicapienhanced/api` readiness for `/album`, `/login/qr/*`, `/album/sublist`, `/record/recent/album` and 4-level/1-bit cover preview quality.
4. (Awaiting USB device) Actual panel controller ID (`0x70`: SSD1677 vs SSD2677), refresh timing, and IMU physical axis orientation.
