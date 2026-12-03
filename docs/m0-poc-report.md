# PaperCrate Milestone 0 (M0) PoC Report

Date: 2026-12-03  
Host: macOS 27.0 (`BuildVersion 26A428`)  
Branch: `spike/m0-mac-netease-poc`

---

## 1. Firmware Scaffold & Toolchain Verification

- Exported `firmware/` via `codecraft new --target esp-idf/reterminal-sticky --example epd_hello` using `codecraft 0.5.1`.
- Toolchain verified against `ESP-IDF v6.0.2` (`~/.espressif/v6.0.2/esp-idf/export.sh`, `xtensa-esp-elf-gcc 15.2.0`, Python `3.14.6`):
  - `codecraft verify-project firmware`: `passed` (`source_digest: 61d520210b143293e679a365248a7c8ef508e0f05bc4cd1c5cdaae0569806b4f`)
  - `codecraft lock-project firmware --toolchain`: `passed`
  - `codecraft build-project firmware`: `passed` (`exit_code: 0`, `device_verification: not_run`)

---

## 2. Mac-Side PoC Results

### PoC #1: `media-control` on macOS 27
- Installed `media-control 0.9.1` via Homebrew (`/opt/homebrew/Cellar/media-control/0.9.1`).
- Executed `media-control get`: exited cleanly (`exit_code: 0`, output `null` while no active media session was playing; no `Operation not permitted` / `kMRMediaRemoteFrameworkErrorDomain` error observed).
- Live `NeteaseMusic.app` (`com.netease.163music`, v3.1.14) metadata/artwork capture & `play`/`pause` verification script created at `mac-bridge/poc/test_media_control.py` — **pending live playback session** (user was not actively playing a track during automated run).

### PoC #2: `orpheus://` Full Album Playback & Accessibility Fallback
- Executed `mac-bridge/poc/test_album_play.py --album-id 18918` and `open "orpheus://song/186145"`:
  - `open "orpheus://album/18918"` exited `0` and launched `NeteaseMusic` (`com.netease.163music`).
  - However, `media-control get` remained `null` after 3.0–3.5 s for both `orpheus://album/18918` and `orpheus://song/186145`.
  - `osascript` Accessibility check returned `“osascript”不允许辅助访问。 (-25211)` on the first run and `NO_WINDOWS` on the second run (client had no open playback window / was not logged in or Accessibility permission was not granted to the terminal host).
- **Conclusion & Implication for M2**:
  - `orpheus://album/<id>` alone cannot be assumed to auto-start playback on NetEase Music v3.1.14 without an active logged-in session and UI confirmation.
  - Once the user opens and logs into NetEase Music and grants Accessibility permission (if needed), re-run `mac-bridge/poc/test_album_play.py` to confirm whether `orpheus://album/<id>` plays directly or only opens the album detail page (requiring AXUIElement click on "播放全部").

### PoC #3: Option B NetEase API (`@neteasecloudmusicapienhanced/api`) & Cover Pipeline
- Installed `@neteasecloudmusicapienhanced/api@^4.25.0` in `mac-bridge/ncm-api/` and ran `mac-bridge/poc/test_ncm_api.mjs 18918`:
  - `api.album({ id: '18918' })` returned HTTP `200`, code `200`, `albumName: "Jay"`, `artist: "周杰伦"`, `trackCount: 10`, `firstTrack: { id: 186145, name: "可爱女人" }`, and downloaded cover JPEG (`121614` bytes).
  - `api.login_qr_key({})` returned HTTP `200`, code `200`, `hasUnikey: true`.
- Ran `mac-bridge/poc/cover_preview.py` (Pillow `12.3.0`, CJK font `Hiragino Sans GB.ttc`) on `album_18918.jpg`:
  - Generated 800×480 4-level grayscale mockup (`album_18918_gray4_800x480.png`) and 1-bit Floyd-Steinberg dithered mockup (`album_18918_mono_fs_800x480.png`) in `mac-bridge/poc/poc_output/` (gitignored).
  - Both cover quality and Chinese metadata rendering verified visually.

---

## 3. Remaining Hardware M0 Checks (Awaiting reTerminal Sticky USB Connection)

No CH343P serial device was attached during this run. Before M1 driver implementation, connect reTerminal Sticky via USB-C, confirm serial port, authorize flashing, and verify:
1. Panel controller identification (`0x70`: `0x07` = SSD2677 vs SSD1677 — current BSP supports SSD1677 only).
2. Actual measured refresh timings and visual ghosting for `bsp_epd_update_gray4()` vs `bsp_epd_update(..., false)`.
3. LSM6DS3TR-C (`0x6A` on `I2C1`) physical axis mapping for landscape, portrait, flat, and tilt directions.
4. GT911 (`0x5D`/`0x14` on `I2C0`) touch coordinate Y-axis flip and swipe responsiveness.
