# PaperCrate Read Pico (小纸 Pico) Requirements Specification

Date: 2026-12-03  
Status: Planned / Host B0-B1 in progress (`experimental` until physical acceptance passes)  
Upstream Firmware Baseline: `MindReset/read_pico_firmware@6a247cc94420b85c650b32a6b2c063a360070eee`

## 1. Hardware Target & Verified Source Constraints

| Item | Specification (from `read_pico_firmware@6a247cc9`) | Status / Notes |
| --- | --- | --- |
| **Product Naming** | Chinese: 小纸 Pico; English: Read Pico | Never expose internal codename `Read/0` in user-facing copy |
| **Target & SDK** | `esp-idf/read-pico` (ESP32-S3, ESP-IDF `v6.1` / `dependencies.lock` `6.1.0`) | Isolated from Sticky's ESP-IDF `6.0.2` toolchain & build dir |
| **Compute & Memory** | ESP32-S3 (240 MHz), 16 MB Flash, 8 MB Octal PSRAM | Official `sdkconfig.defaults` uses 120 MHz (`ZB25VQ128`); `sdkconfig.ci` is compile-only |
| **Partition Table** | `partitions_16M.csv` (`factory` `0x400000` at `0x10000`, `storage` FAT `0x500000`) | Supersedes outdated 2 MB / SPIFFS examples in `ONBOARDING.md` |
| **Display (4.7" EPD)** | `E0470_DISPLAY` (`1216×684` native, 16-bit parallel LCD, `epdiy` + `e0470_epaper_waveform`, 16 gray levels / 4bpp) | Official UI portrait is `684×1216` via `EPD_ROT_INVERTED_PORTRAIT` |
| **Touch & Keys** | `CST836U` (I²C `0x15`, 2-point) + 3 capacitive key zones (`KEY1`, `KEY2`, `KEY3`) | No physical GPIO buttons; keys are touch-region events |
| **Accelerometer** | `SC7A20H` (I²C `0x19`, 3-axis accelerometer ONLY — **no gyroscope**) | Must use `read_pico_accel_to_device()` + accel-only FSM |
| **PMU & Power Rails** | `CW32L010` PMU (`0x2A`) + `SY7636A` (`0x62`) + `FCA9555` IOE (`0x20..0x27`) | Factory VCOM is read from PMU at boot after `read_pico_init()` |
| **Physical Unit Identity** | Connected port observed on host: `/dev/cu.usbmodem2101`; board revision, PMU FW, Flash chip ID | `unknown` until verified on-device in Stage 2 |

### Non-Negotiable Hardware Rules

1. **PMU & VCOM**: Preserve `read_pico_init()` followed by `read_pico_pmu_vcom_get()`. Never add VCOM calibration writes, SY7636A voltage/VCOMCTL/VLDO tuning, or waveform modification in PaperCrate.
2. **Flash HPM Link Constraint**: Preserve `WHOLE_ARCHIVE` (or verified equivalent) on `read_pico` so `read_pico_flash_hpm.c` override symbols are not dropped by the linker.
3. **Serial Display Ownership**: Only a single display execution context may invoke `epdiy` refreshes; network tasks and input callbacks must never refresh concurrently. Failed refreshes must not advance `last_frame_ver`.
4. **PSRAM Budget**: Do not copy Sticky's 16-slot cache (`16 × 415,872 B ≈ 6.65 MB` exceeds safe budget alongside `epdiy` `front_fb` + `back_fb` + `2×difference_fb` + Wi-Fi/LWIP buffers). Use a byte-budgeted LRU (e.g., 2–4 `mono` preview frames initially, tuned after heap/PSRAM measurement).

**Experimental waveform — pending device acceptance.** The current 14-zone EPDW implementation is retained for evaluation. The factory VCOM requirement and the released waveform baseline still apply. Before promoting the experiment, record the panel revision, tested temperature range, repeated DU/GL16/GC16 display results, and recovery after a failed refresh. [Current waveform and refresh behavior](../firmware-read-pico/devices/read-pico/reference/display-refresh.md).

---

## 2. Confirmed Product & Interaction Requirements

### 2.1 Posture & Playback Semantics

- **Mac Audio Responsibility**: Mac Bridge continues to handle all audio playback (`album_player` / `netease_mirror`). Read Pico acts strictly as the wireless display & control surface. Single active control device in v1.
- **Landscape (`1216×684` · Desktop Player View)**: Stable landscape sends explicit `play`; horizontal touch swipe skips `next_track` / `prev_track`.
- **Portrait (`684×1216` · Record Sleeve View)**: Stable portrait sends explicit `pause`; horizontal touch swipe browses album sleeves (`mono` fast refresh → 2 s dwell or tap commits `select_album` and upgrades to `gray16` refined refresh).
- **Flat Guard**: `|az| > 0.88g` holds current playback state and suppresses posture transitions.
- **Tilt-to-Browse**: **Disabled by default in v1** because `SC7A20H` lacks a gyroscope; touch swipe and `KEY1`/`KEY3` remain active for album browsing.
- **Accel-Only Posture FSM**: Implemented as an explicit `posture_fsm_update_accel_only()` path using low-pass gravity filtering, `|a|` magnitude gating around `1g`, sliding-window acceleration variance/delta stability, hysteresis, and invalidation on I²C read failure or stale samples. Never pass zero-filled gyro values to the 6-axis Sticky path.

### 2.2 Capacitive Keys & Power Key Mapping (Confirmed)

| Control | Confirmed v1 Behavior |
| --- | --- |
| **`KEY1` / `KEY3`** | Previous / next album preview (`mono` fast refresh → 2 s dwell or tap confirm) |
| **`KEY2` (short press)** | Manual full-screen `gray16` refined refresh |
| **`KEY2` (long press)** | Enter system / Wi-Fi provisioning menu (`PaperCrate-Setup` SoftAP + return) |
| **PMU Power Key** | Official Read Pico lock / sleep sequence (cleanly wind down display & Wi-Fi before sleep; **does NOT send `pause` to Mac**, allowing Mac playback to continue) |

### 2.3 Error & Offline Degradation

- **PMU Read Failure**: Display battery as unknown (`--` / omitted); never fabricate `0%` or `100%`.
- **Bridge Offline**: Retain the last valid album framebuffer with an `OFFLINE` status indicator; on reconnect, sync current state without replaying stale playback commands.
- **Profile Mismatch**: At startup, check `GET /api/health` `profiles` (and optionally `GET /api/capabilities`) for `read-pico-v1`. If missing/incompatible, render a clear error state and refuse to fetch or blit Sticky frames.

---

## 3. Display Profile & Protocol (`read-pico-v1`)

See [protocol/spec.md](../protocol/spec.md) for exact byte layouts, coordinate mapping, headers, and validation rules:

- **Default Legacy Profile**: Omitting `profile` preserves `reterminal-sticky-v1` (`mono` = 48,000 B, `gray4` = 96,000 B).
- **Read Pico Profile (`read-pico-v1`)**:
  - Wire transport dimensions: fixed `1216×684` (native panel buffer orientation).
  - `mono` (1bpp, stride `152` B): `103,968` bytes (`1 = white, 0 = black`).
  - `gray16` (4bpp, stride `608` B): `415,872` bytes (`0 = black .. 15 = white`, even `x` in low nibble `[3:0]`, odd `x` in high nibble `[7:4]`).
  - Mac Bridge renders both `684×1216` portrait (rotated via `EPD_ROT_INVERTED_PORTRAIT`: `(px, py) -> (py, 683 - px)`) and `1216×684` landscape into native `1216×684` payloads, isolating `_FRAME_CACHE` keys by `(profile, packing_version, orient, fmt, ...)`.

---

## 4. Acceptance Matrix (Current Status)

| Case | Scope | Current Status |
| --- | --- | --- |
| `sticky-backward-compatibility` | Existing Sticky API, renderer, and C99 FSM tests | Pending B1 verification |
| `pico-render-contract` | `1216×684` / `684×1216` layout, `mono` 103,968 B, `gray16` 415,872 B nibble packing, cache isolation | Pending B1 verification |
| `profile-mismatch` | Unknown `profile` or invalid `(profile, fmt)` returns HTTP `400` | Pending B1 verification |
| `device-identity` / `boot` / `display-pattern` | CodeCraft `read-pico` layer & physical unit on `/dev/cu.usbmodem2101` | `not_run` (Stage 2) |
| `touch-keys` / `motion` / `power-status` / `sleep-wake` | Physical input, `SC7A20H` accel FSM, `CW32L010` PMU, sleep without Mac pause | `not_run` (Stage 2) |
| `full-album-playback` / `desktop-mirror` | End-to-end audio & artwork sync on physical Read Pico | `not_run` (Stage 2) |
