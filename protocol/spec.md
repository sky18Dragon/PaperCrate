# PaperCrate Wi-Fi Protocol Specification (v2)

> Backward-compatible with **v1 (`reterminal-sticky-v1`)**. All existing v1 endpoints, payload sizes, and default behaviors remain unchanged when the optional `profile` query parameter is omitted.

## 1. Service Discovery & Transport

- **mDNS Service**: `_papercrate._tcp.local`, port `8787` (TXT: `ver=1`, `proto=ws+http`).
- **Firmware connection**: Sticky and Read Pico use the host/IP and port saved in device NVS by the provisioning portal.
- **Control Channel**:
  - **HTTP Polling + Commands** (used by current firmware clients): `GET /api/health` polling + `POST /api/cmd` JSON commands.
  - **WebSocket** (also served by Mac Bridge): `ws://<host>:8787/ws` for push `state` broadcasts and JSON `cmd` messages.
- **Frame Asset Channel**: HTTP/1.1 at `http://<host>:8787`.

---

## 2. Display Profiles & Pixel Packing Contracts

### 2.1 Profile Summary

| Profile ID (`profile`) | Device | Logical Portrait | Logical Landscape | Wire Size | Formats (`fmt`) & Payload Bytes |
| --- | --- | --- | --- | --- | --- |
| `reterminal-sticky-v1` *(default)* | Seeed reTerminal Sticky (3.97" SSD1677) | `480×800` | `800×480` | `480×800` | `mono` (`48000` B) / `gray4` (`96000` B) |
| `read-pico-v1` | MindReset Read Pico / 小纸 Pico (4.7" E0470) | `684×1216` | `1216×684` | `1216×684` | `mono` (`103968` B) / `gray16` (`415872` B) |

- `gray4` **always** means 4-level / 2 bpp (`reterminal-sticky-v1` only). Read Pico uses the explicit `gray16` format name for 16-level / 4 bpp.
- Unknown `profile` values or mismatched `(profile, fmt)` pairs (e.g., `profile=read-pico-v1&fmt=gray4` or `profile=reterminal-sticky-v1&fmt=gray16`) are rejected with **HTTP `400`**.

### 2.2 `reterminal-sticky-v1` Coordinate & Packing Contract (Physically Verified)

Verified physically on reTerminal Sticky (`SSD1677`, `bsp_epd` logical `480×800` portrait framebuffer):

- **Portrait orientation** (USB-C bottom, 3 buttons right, `px: 0..479`, `py: 0..799`):
  - `bsp_x = px`, `bsp_y = py`
- **Landscape orientation** (3 buttons top, USB-C right, `lx: 0..799`, `ly: 0..479`):
  - `bsp_x = 479 - ly`, `bsp_y = lx` (`ROTATE_270`)

Binary payload formats (ready to pass directly to `bsp_epd_update` / `bsp_epd_update_gray4` with zero MCU rotation):

| Format | `fmt` param | Size | Stride | Packing |
| --- | --- | --- | --- | --- |
| Monochrome | `mono` | `48000` bytes | `60` B | `1 bpp`, MSB first (`1 = white`, `0 = black`) |
| 4-Level Grayscale | `gray4` | `96000` bytes | `120` B | `2 bpp`, MSB first (`0 = black .. 3 = white`) |

### 2.3 `read-pico-v1` Coordinate & Packing Contract (Derived from `read_pico_firmware@6a247cc9`)

Derived from `MindReset/read_pico_firmware` (`components/epdiy/src/displays.c`, `components/epdiy/src/epdiy.c`, and `components/read_pico/read_pico_init.c` with `E0470_DISPLAY` `1216×684` and `EPD_ROT_INVERTED_PORTRAIT`). Physical on-device acceptance on Read Pico remains `not_run` until Stage 2.

Because logical portrait width `684` is not divisible by `8`, wire transport **always** uses the native `1216×684` panel orientation (`1216` is divisible by both `8` and `2`), rotated on Mac Bridge:

- **Landscape orientation** (`lx: 0..1215`, `ly: 0..683`, top of portrait rotated 90° CCW to left):
  - `wire_x = lx`, `wire_y = ly` (identity)
- **Portrait orientation** (`px: 0..683`, `py: 0..1215`, matching `epdiy.c` `_rotate()` for `EPD_ROT_INVERTED_PORTRAIT`):
  - `wire_x = py`, `wire_y = 683 - px` (`ROTATE_90`)

Binary payload formats (native `1216×684` row-major, `wire_y` from `0..683`, `wire_x` from `0..1215`):

| Format | `fmt` param | Size | Stride | Packing |
| --- | --- | --- | --- | --- |
| Monochrome | `mono` | `103968` bytes | `152` B | `1 bpp`, MSB first (`1 = white`, `0 = black`); MCU expands to 4bpp for `epdiy` |
| 16-Level Grayscale | `gray16` | `415872` bytes | `608` B | `4 bpp`, `0 = black .. 15 = white`: `byte[y * 608 + x / 2]`, **even `x` in low nibble `[3:0]`**, **odd `x` in high nibble `[7:4]`** (matches `epdiy.c` `epd_draw_pixel` / `epd_copy_to_framebuffer`) |

---

## 3. JSON Messages (`state` & `cmd`)

### 3.1 Server → Device (`state`)

```json
{
  "type": "state",
  "mode": "album_player",
  "playing": true,
  "shelf": "crate",
  "album_index": 2,
  "album_count": 24,
  "album_id": "18918",
  "album_name": "Jay",
  "track_title": "可爱女人",
  "artist": "周杰伦",
  "track_index": 0,
  "track_count": 10,
  "publish_time": 973526400000,
  "cover_hash": "a1b2c3d4",
  "frame_ver": 42
}
```

- `mode`: `"album_player"` (Mac bridge streaming full album from `@neteasecloudmusicapienhanced/api`) | `"netease_mirror"` (`media-control` mirroring desktop NetEaseMusic) | `"idle"`.

### 3.2 Device → Server (`cmd`)

```json
{
  "type": "cmd",
  "action": "select_album",
  "shelf": "crate",
  "album_index": 2,
  "posture": "landscape",
  "battery_pct": 82,
  "ext_pwr": true,
  "cmd_id": "5f3a90c1"
}
```

Supported `action` values:
- `"play"` — explicit resume/play (Sticky and Read Pico: stable `PORTRAIT`; never toggle)
- `"pause"` — explicit pause (Sticky and Read Pico: stable `LANDSCAPE`; never toggle)
- `"next_track"` / `"prev_track"` — skip track inside active playback
- `"play_track"` — jump to `track_index` (0-based int, required) of the album being played; sent by a portrait "Up Next" row tap. Ignored unless `album_index` (and `shelf_ver`, when sent) match the current state and the album is loaded in the local player.
- `"select_album"` — commit `shelf` (`"crate"`) + `album_index` after 2-second dwell or tap. Optional boolean `"autoplay"` decides whether playback starts; Sticky and Read Pico always send it (`true` only in portrait). When omitted (older firmware), playback starts unless `posture == "portrait"`. Re-selecting the album already loaded in the local player keeps its current track and position; only playing / paused changes.
- `"switch_shelf"` — retained no-op compatibility action
- `"heartbeat"` — periodic telemetry (`battery_pct`, `ext_pwr`, `posture`)

### Portrait now-playing tap zones

The portrait frame is an Apple-HIG style player: artwork, title, artist — album, an "Up Next" list of the
next three tracks (rendered from the player queue, absent outside the local album player), an album
position bar, and a glyph-only prev / play-pause / next row anchored to the bottom edge. Firmware hit-tests
taps in the portrait UI frame (origin top-left) with the constants in `core/now_playing_hit.h`, which
`mac-bridge/tests/test_now_playing_zones.py` keeps equal to `NOW_PLAYING_LAYOUT` in the renderer:

| Profile | Canvas | Up Next rows (`y`) | Transport row (`y >=`, split into thirds of the width) |
| --- | --- | --- | --- |
| `reterminal-sticky-v1` | `480×800` | `506 + 46·row`, rows `0..2` | `688`: prev / play-pause / next |
| `read-pico-v1` | `684×1216` | `727 + 57·row`, rows `0..2` | `1056`: prev / play-pause / next |

An Up Next row maps to `track_index + 1 + row` and is ignored past `track_count`. Play-pause sends `"pause"`
while `playing`, otherwise `"play"`. Read Pico's bezel `KEY2` short press is play-pause in portrait (redraw on
the landscape shelf), matching the on-screen row above `KEY1` / `KEY2` / `KEY3`.

---

## 4. HTTP Endpoints

- `GET /api/health` → compact payload (stays well under Sticky's 1024-byte RX buffer):
  ```json
  {
    "ok": true,
    "lan_ip": "192.168.1.10",
    "port": 8787,
    "mode": "album_player",
    "auth": true,
    "crate_count": 24,
    "protocol_version": 2,
    "profiles": ["reterminal-sticky-v1", "read-pico-v1"],
    "state": { "...": "..." }
  }
  ```
- `GET /api/capabilities` → full display profile descriptors:
  ```json
  {
    "protocol_version": 2,
    "default_profile": "reterminal-sticky-v1",
    "profiles": {
      "reterminal-sticky-v1": {
        "label": "Seeed reTerminal Sticky 3.97\"",
        "wire_size": [480, 800],
        "logical_sizes": {"portrait": [480, 800], "landscape": [800, 480]},
        "formats": {"mono": {"bytes": 48000, "stride": 60, "bpp": 1}, "gray4": {"bytes": 96000, "stride": 120, "bpp": 2}},
        "default_fmt": "gray4",
        "packing_version": "sticky-v1"
      },
      "read-pico-v1": {
        "label": "MindReset Read Pico 4.7\"",
        "wire_size": [1216, 684],
        "logical_sizes": {"portrait": [684, 1216], "landscape": [1216, 684]},
        "formats": {"mono": {"bytes": 103968, "stride": 152, "bpp": 1}, "gray16": {"bytes": 415872, "stride": 608, "bpp": 4}},
        "default_fmt": "gray16",
        "packing_version": "pico-v1"
      }
    }
  }
  ```
- `GET /api/shelf?kind=crate` → JSON object with `kind`, `shelf_ver` and `albums`. Each album has `index`, `id`, `name`, `artist`, `track_count`, `publish_time` and `cover_hash`.
- `POST /api/cmd` → accepts `cmd` JSON object and returns updated `state` JSON.
- `GET /api/frame/current?fmt=<fmt>&orient=landscape|portrait&profile=<profile>`
  - Defaults: `profile=reterminal-sticky-v1`, `fmt=gray4`, `orient=landscape`.
  - Binary payload (`48000`, `96000`, `103968`, or `415872` bytes) with headers: `X-Frame-Hash`, `X-Frame-Ver`, `X-Display-Profile`, `X-Frame-Width`, `X-Frame-Height`, `X-Frame-Bytes`, `Content-Type: application/octet-stream`.
- `GET /api/shelf/{kind}/{index}/frame?fmt=<fmt>&orient=landscape|portrait&profile=<profile>`
  - Defaults: `profile=reterminal-sticky-v1`, `fmt=mono`, `orient=landscape`.
  - Same binary headers and `400` validation on unknown `profile` or invalid `(profile, fmt)`.
  - Optional `shelf_ver` pins the index to the shelf revision observed in `state`. A stale preview request returns HTTP `409`.
- `GET /api/preview.png?orient=landscape|portrait&fmt=<fmt>&profile=<profile>` (loopback only)
  - Defaults: `profile=reterminal-sticky-v1`; if `fmt` is omitted, defaults to the profile's `default_fmt` (`gray4` or `gray16`).

Updated firmware invalidates its preview cache when `state.shelf_ver` changes. Index-based selection commands with an outdated `shelf_ver` return the latest state without committing the selection. Clients may omit the field to use the legacy index behavior.

`battery_pct: null` reports an unknown battery reading. A change in battery percentage or external power advances `frame_ver`. Battery state is kept per device (by LAN address), so `frame_ver` advances only for the device whose reading changed; compare it for inequality with the last value the same device received. Sticky and Read Pico draw a 5-level battery glyph without a percentage label and only send a battery `heartbeat` when that level (20% steps, 2% hysteresis), external power, or reading validity changes.

`cmd_id` is optional: 1–64 characters of `[0-9A-Za-z_-]`, new for every command and unchanged when the client resends it after a transport failure. The bridge runs each recent `cmd_id` once and answers a repeat with the current state. Commands without it are always executed.

Requests to `POST /api/cmd` and `/ws` that carry a browser `Origin` other than the local console are rejected (`403`, or close code `1008`). Device clients do not send `Origin`.
