# PaperCrate M4 Acceptance Report

**Release**: `v1.0.0` (`feat/m4-tuning-release` -> `develop` -> `main`)  
**Target Hardware**: Seeed Studio reTerminal Sticky (`esp-idf/reterminal-sticky`, ESP-IDF `v6.0.2`)  
**Companion Host**: macOS 27.0 (`BuildVersion 26A428`), `media-control 0.9.1`, Node `@neteasecloudmusicapienhanced/api`, FastAPI + Pillow + `/usr/bin/afplay`  

---

## 1. Key Fixes & Polish Applied in M4

1. **Crisp E-Ink Typography, Vector Badges & 4-Level Cover Dithering (`mac-bridge/src/papercrate/epd_renderer.py`)**:
   - Replaced missing Unicode `❚❚` / `▶` glyphs with crisp vector Pause bars and Play triangles rendered inside solid-black status badges (`PLAYING` / `PAUSED`).
   - Switched typography from thin W3 anti-aliased gray to thresholded pure-black `Hiragino Sans GB W6` / `STHeiti SC Medium` weights so Chinese and Latin glyphs stay razor-sharp on the 3.97" EPD.
   - Upgraded album artwork pipeline to `autocontrast` + sharpening + 4-level (`0/85/170/255`) Floyd-Steinberg dithering.
2. **Full-Album Song URL Resolution (`mac-bridge/ncm-api/server.mjs`)**:
   - Switched `/song/url` primary resolver from `song_url_v1` (which failed with `502 xeapi public key is missing`) to `api.song_url(br: 320000)` with `song_url_v1` retained as fallback.
   - Removed noisy startup `generateConfig()` call so `ncm-api` binds `127.0.0.1:8788` cleanly without errors.
3. **Startup Readiness Synchronization (`mac-bridge/run.sh`, `app.py`, `controller.py`)**:
   - Added `/health` readiness polling before `refresh_shelves()`, eliminating the race condition where Uvicorn booted before Node `127.0.0.1:8788` started listening (`crate_count: 0`).
   - Updated LAN IP detection in both `app.py` (`_get_lan_ip`) and `run.sh` to skip virtual proxy interfaces (`utun*` / `198.18.0.0/15`).
4. **Non-Blocking Audio Start & Horizontal Auto-Play (`album_player.py`, `controller.py`, `main.c`)**:
   - Moved `AlbumPlayer` track download and `/usr/bin/afplay` launch onto a background daemon thread so `POST /api/cmd` responds under 200 ms without hitting Sticky's 2.5 s HTTP client timeout.
   - Tracked `_loaded_album_id` and `autoplay` posture semantics so placing Sticky horizontally automatically starts/resumes the selected album, including initial boot posture synchronization (`Boot landscape sync -> play`).

---

## 2. Compiled & Automated Verification

> Compilation and host/Python unit tests prove syntax, protocol contracts, renderer output, and state-machine logic without touching hardware.

| Check | Command | Result |
| --- | --- | --- |
| Posture FSM C99 unit tests | `clang -std=c99 -Wall -Wextra -Werror ... test_posture_fsm.c posture_fsm.c -lm` | 6/6 tests PASSED |
| Minimal JSON parser C99 tests | `clang -std=c99 -Wall -Wextra -Werror ... test_mini_json.c mini_json.c` | PASSED |
| Mac Bridge JS syntax | `node --check mac-bridge/ncm-api/server.mjs` | PASSED |
| Launcher shell syntax | `bash -n mac-bridge/run.sh` | PASSED |
| Mac Bridge Python suite | `cd mac-bridge && PYTHONPATH=src .venv/bin/pytest -v tests/` | 11/11 tests PASSED (`test_epd_renderer.py`, `test_app_api.py`, `test_album_player.py`) |
| Firmware lock & build | `codecraft lock-project . && codecraft build-project .` (ESP-IDF v6.0.2) | PASSED (`1006944` bytes in 3 MB `factory` partition) |

---

## 3. Physical On-Device & Live System Acceptance

> All items below were directly verified on `/dev/cu.usbmodem5C843369951` (USB-C attached reTerminal Sticky), live macOS host `192.168.11.153:8787`, and confirmed hands-on by the user.

- **SoftAP Wi-Fi Provisioning (`PaperCrate-Setup` / `192.168.4.1`)**:
  - Fast STA pre-scan completed cleanly in `1601 ms` (6 unique 2.4 GHz APs) with non-blocking async APSTA refresh.
  - Portal form rendered cleanly, persisted Wi-Fi + Mac Bridge IP into NVS, rebooted into STA mode (`192.168.17.243`), and connected to `192.168.11.153:8787`.
- **EPD Display & Typography**:
  - Panel refresh measured at `1219 ms` (`gray4`); verified sharp CJK/Latin rendering, clean vector Play/Pause badge with zero tofu boxes, and 4-level dithered covers.
- **Posture Automation (`LSM6DS3TR-C`)**:
  - **Horizontal (`POSTURE_LANDSCAPE`)**: Automatically plays the displayed album through Mac audio (`ALBUM STREAM`).
  - **Vertical (`POSTURE_PORTRAIT`)**: Pauses playback and switches card layout to `480×800` portrait.
  - **Flat (`POSTURE_FLAT`)**: Holds current playback state without spurious triggers.
- **Browsing & Controls**:
  - **Touch (`GT911`) & Tilt-and-Return**: Smooth horizontal swipe and tilt pulses preview neighboring covers quickly and confirm auto-play after 2-second dwell.
  - **Physical Buttons (`GPIO4/5/6`)**: `UP` / `DOWN` short press switches between 「私人唱片架」 (`crate`) and 「近期聆听」 (`recent`); long holds behave as specified (`AI` 2s deep sleep, `UP+DOWN` 2s portal mode).
  - **Dual-Mode Mirror (`NETEASE SYNC`)**: Actively playing music in `NeteaseMusic.app` automatically hands display/control to `media-control`, supporting vertical pause and horizontal resume.
