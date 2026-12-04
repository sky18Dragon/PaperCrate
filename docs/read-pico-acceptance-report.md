# PaperCrate Read Pico Acceptance Report

**Branch**: `feat/read-pico-support` (HEAD at implementation `408f997` + docs)  
**Target Hardware**: MindReset Read Pico (`小纸 Pico`, 4.7" `1216×684` `E0470` 16-level grayscale EPD, ESP32-S3, `esp-idf/read-pico`, ESP-IDF `v6.1`)  
**Sibling Hardware Preserved**: Seeed Studio reTerminal Sticky (`firmware/`, `esp-idf/reterminal-sticky`, ESP-IDF `v6.0.2` — untouched)  
**Companion Host**: `/Applications/PaperCrate.app` (`mac-bridge` v2 with `reterminal-sticky-v1` & `read-pico-v1`) on macOS (`192.168.11.153:8787`)  

---

## 1. Architecture & Implementation Summary

1. **Two-Layer Device Isolation**:
   - **CodeCraft Device Layer** (`codecraft-ai-hardware` branch `feat/v0.5/read-pico-support` @ `2b85486`): registered `devices/read-pico` (`esp-idf/read-pico`, `ESP-IDF v6.1`) wrapping MindReset's official `read_pico_init()` bring-up, mandatory factory VCOM loading via `read_pico_pmu_vcom_get()` + `epd_set_vcom()`, serial mutex, underrun fallback, and HV rail control (`bsp_epd.c`). No private application code, Wi-Fi credentials, cookies, or unsanitized logs were placed in CodeCraft.
   - **PaperCrate Application Layer** ([firmware-read-pico/](../firmware-read-pico/)): exported cleanly via `codecraft new` and locked separately (`codecraft.lock` pinned to `ESP-IDF v6.1`), leaving Sticky's [firmware/](../firmware/) (`ESP-IDF v6.0.2`) and toolchain `~/.espressif/v6.0.2` untouched.
2. **Mac Bridge Protocol v2 & 16-Level Grayscale Renderer (`mac-bridge/`, `protocol/spec.md`)**:
   - Kept `GET /api/health` compact (`protocol_version: 2`, `profiles: ["reterminal-sticky-v1", "read-pico-v1"]`) within Sticky's `<768 B` budget and added `GET /api/capabilities` for detailed profile metadata.
   - Added `read-pico-v1` renderer in `epd_renderer.py`: Swiss-grid `1216×684` landscape & `684×1216` portrait layouts, Pillow `ROTATE_90` matching `epdiy`'s `EPD_ROT_INVERTED_PORTRAIT`, `mono` MSB-first (`103,968 B`, stride `152`), `gray16` 4bpp packed nibbles (`415,872 B`, stride `608`, even `x` `[3:0]` / odd `x` `[7:4]`, `0=black..15=white`), `X-Display-Profile` / `X-Frame-*` headers, strict HTTP `400` validation, and profile + `packing_version` cache key isolation.
3. **Dedicated Accelerometer-Only Posture FSM (`SC7A20H`)**:
   - Read Pico has no gyroscope; [posture_fsm.c](../firmware-read-pico/devices/read-pico/targets/examples/epd_hello/main/core/posture_fsm.c) implements `posture_fsm_update_accel_only()` without zero-filling gyro data (tilt-to-browse disabled in v1).
   - Verified hardware device axes (`read_pico_accel_read()`): `+X` = portrait top (`+890 mg` upright on stand), `+Y` = portrait left / USB-C edge, `+Z` = glass normal (`+900 mg` flat). Supports `800 ms` dwell, `1500 ms` cooldown, `0.82g..1.18g` norm gate, 8-sample stability window, I²C/NaN invalidation, and automatic **180° landscape flip** (`landscape_flip_180 = (lp_y > 0)`) covering both 90° CW (USB-C on top) and 90° CCW (USB-C on bottom) placements.
4. **Power, Safety, Touch & Cache (`firmware-read-pico/.../main/`)**:
   - Enforces factory VCOM check on boot (`bsp_epd_vcom_loaded`); application exposes zero VCOM, `SY7636A`, or waveform calibration write paths.
   - Polls `CW32L010` PMU battery/charge state (omits `battery_pct` in `POST /api/cmd` when invalid), supports `PaperCrate-Setup` SoftAP (`192.168.4.1`), 4-slot PSRAM `mono` LRU cache (`415,872 B`), orientation-aware `CST836U` touch swipes + `KEY1`/`KEY2`/`KEY3`, `2 s` dwell upgrade from `MODE_DU` (`mono`) to `MODE_GC16`/`MODE_GL16` (`gray16`), `8 s` idle HV rail power-off, and official light sleep + `GPIO41` wake **without sending `pause` to Mac**.

---

## 2. Host Checks & Automated Verification

> All host unit tests, syntax checks, Python API/renderer tests, and project drift checks below ran on the host machine and passed after final edits.

| Check | Command | Observed Result |
| --- | --- | --- |
| Read Pico Posture FSM (C99) | `clang -std=c99 -Wall -Wextra -Werror ... test_posture_fsm_accel.c posture_fsm.c -lm` | **6/6 suites PASSED** (flat, portrait/landscape, 180° flip, jitter rejection, rapid rotation, invalid/NaN reset) |
| Read Pico 4bpp / 180° helpers (C99) | `clang -std=c99 -Wall -Wextra -Werror ... test_mono_expand.c mono_expand.c` | **4/4 suites PASSED** (LUT nibbles, full `415,872 B` frame, `gray16`/`mono` 180° round-trip) |
| Read Pico Minimal JSON (C99) | `clang -std=c99 -Wall -Wextra -Werror ... test_mini_json.c mini_json.c` | **PASSED** (`protocol_version: 2`, `profiles` array matching, URL decode) |
| Sticky Regression (C99) | `clang -std=c99 -Wall -Wextra -Werror ... firmware/tests/test_posture_fsm.c` & `test_mini_json.c` | **6/6 posture + mini_json PASSED** (zero regressions) |
| Mac Bridge Node & Shell | `node --check mac-bridge/ncm-api/server.mjs && node --test mac-bridge/tests/test_ncm_api.mjs && bash -n mac-bridge/run.sh` | **1/1 test PASSED**, syntax exit 0 |
| Mac Bridge Python Suite | `cd mac-bridge && PYTHONPATH=src .venv/bin/pytest -v tests/` | **29/29 PASSED** (23 existing + 6 Read Pico renderer/API tests, `/api/health` `<768 B` budget intact) |
| CodeCraft Project Drift | `codecraft verify-project /Users/zhanghuilong/Documents/PaperCrate/firmware-read-pico` | **PASSED** (`drift: []`) |
| macOS Swift Tests | `cd mac-bridge/macos-app && swift run PaperCrateCoreTestRunner` | **Blocked on host env** (Swift 6.4.2 XCBuild `SessionFailedError: Unknown error parsing property list`; no `.swift` code changed in this task) |

---

## 3. Native Build, Toolchain Lock & CI

- **Toolchain & Lock**: `codecraft lock-project . --toolchain` (`ESP-IDF v6.1`, `xtensa-esp-elf-gcc 15.2.0`, `sdk_commit: fff9895c82d744c7237be8847347bdd1b07c6643`) — **PASSED**.
- **Native ESP32-S3 Build**: `codecraft build-project .` — **PASSED** (`exit_code: 0`).
- **Binary Footprint**: `epd_hello.bin` `1,110,480 B` (`~1.06 MiB`), leaving `74%` free inside the `0x400000` (4 MiB) `factory` partition.
- **CI Isolation**: [.github/workflows/firmware-build.yml](../.github/workflows/firmware-build.yml) runs `firmware-read-pico-build` in `espressif/idf:v6.1` independently alongside Sticky's `espressif/idf:v6.0.2` job.

---

## 4. Authorized Flash & Live Serial Boot Telemetry (`/dev/cu.usbmodem2101`)

- **Transfer**: Flashed `bootloader.bin` (`0x0`), `partition-table.bin` (`0x8000`), and `epd_hello.bin` (`0x10000`, `1,110,480 B`) using `esptool v5.7.0` via `@flash_args` (no `erase-flash`). All 3 segments completed `Hash of data verified`.
- **Serial Boot Telemetry (captured `0..12 s` post-reset)**:
  - Storage & PSRAM: `ESP-IDF v6.1`, 16 MB Flash (`ZB25VQ128` 120 MHz HPM active), `Found 8MB PSRAM device` @ `120MHz` (`SPI SRAM memory test OK`).
  - VCOM & I²C Bus: `Factory VCOM loaded from PMU: 1580 mV`; 5/5 devices ACKed (`0x15 CST836U`, `0x19 SC7A20H`, `0x24 FCA9555`, `0x2A CW32`, `0x62 SY7636A`).
  - Telemetry & Posture: `PMU boot: valid=1 soc=100% batt=4070mV ext_pwr=1`; upright stand sample `X=890mg Y=-43mg Z=387mg` -> `Boot posture=portrait (landscape=0 flip180=0)`.
  - Concurrency & Memory: `Heap[pre_wifi]: internal_free=187819 B, psram_free=4902780 B`; after STA connect (`192.168.16.97` -> `192.168.11.153:8787`), `Heap[post_wifi]: internal_free=110823 B, psram_free=4835916 B` with `WiFi/LWIP prefer SPIRAM` active and zero DMA underruns.

---

## 5. Physical On-Device & Live System Acceptance

> Directly observed and confirmed by the user on the physical Read Pico unit paired with `/Applications/PaperCrate.app` (`read-pico-v1`):

- **SoftAP Provisioning & Bridge Discovery**: Captive portal (`PaperCrate-Setup` / `192.168.4.1`) saved 2.4 GHz Wi-Fi and Mac Bridge `192.168.11.153:8787`, reconnected cleanly, and surfaced `INCOMPATIBLE BRIDGE` guard accurately until `/Applications/PaperCrate.app` was updated to v2 (`read-pico-v1`).
- **16-Level Grayscale Display & NetEase Personal Crate**: After NetEase QR sign-in (`auth: true`, `crate_count: 14`), Read Pico rendered crisp 16-level grayscale `1216×684` / `684×1216` frames (`frame_ver: 21`, `Welcome To New York` / `1989 (Deluxe)` etc.) with clean factory VCOM contrast.
- **Posture Switching & 180° Landscape Auto-Flip**: Upright stand holds `portrait` (paused); both 90° CW (USB-C on top) and 90° CCW (USB-C on bottom) landscape orientations display upright and enter playback with matching touch swipe direction.
- **Touch, Bezel Keys & Sleep**: `KEY1`/`KEY3` & portrait swipes trigger fast `MODE_DU` previews followed by `2 s` dwell upgrade to `gray16`; `KEY2` short forces `GC16` refresh / long enters setup; PMU power key light-sleep keeps Mac audio playing uninterrupted.
