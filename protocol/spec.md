# PaperCrate Wi-Fi Protocol Specification (v1)

## 1. Service Discovery & Transport

- **mDNS Service**: `_papercrate._tcp.local`, port `8787` (TXT: `ver=1`, `proto=ws+http`).
- **Fallback**: Sticky NVS-stored static host/IP (`PAPERCATE_HOST`, port `8787`).
- **Control Channel**: WebSocket at `ws://<host>:8787/ws`.
- **Frame Asset Channel**: HTTP/1.1 at `http://<host>:8787`.

---

## 2. Verified Display Coordinate & Pixel Packing Contract

Verified physically on reTerminal Sticky (`SSD1677`, `bsp_epd` logical `480×800` portrait framebuffer):

- **Portrait orientation** (USB-C bottom, 3 buttons right, `px: 0..479`, `py: 0..799`):
  - `bsp_x = px`, `bsp_y = py`
- **Landscape orientation** (3 buttons top, USB-C right, `lx: 0..799`, `ly: 0..479`):
  - `bsp_x = 479 - ly`, `bsp_y = lx`

Binary payload formats (ready to pass directly to `bsp_epd_update` / `bsp_epd_update_gray4` with zero MCU rotation):

| Format | `fmt` param | Size | Packing |
| --- | --- | --- | --- |
| Monochrome | `mono` | `48000` bytes (`60 × 800`) | `1 bpp`, MSB first (`1 = white`, `0 = black`) |
| 4-Level Grayscale | `gray4` | `96000` bytes (`120 × 800`) | `2 bpp`, MSB first (`0 = black .. 3 = white`) |

---

## 3. WebSocket JSON Messages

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
  "ext_pwr": true
}
```

Supported `action` values:
- `"play"` — explicit resume/play (sent on stable `LANDSCAPE`, never toggle)
- `"pause"` — explicit pause (sent on stable `PORTRAIT`, never toggle)
- `"next_track"` / `"prev_track"` — skip track inside active playback
- `"select_album"` — commit `shelf` (`"crate"` | `"recent"`) + `album_index` after 2-second dwell or tap
- `"switch_shelf"` — toggle between `"crate"` and `"recent"`
- `"heartbeat"` — periodic telemetry (`battery_pct`, `ext_pwr`, `posture`)

---

## 4. HTTP Endpoints

- `GET /api/health` → `{"ok": true, "mode": "...", "auth": true|false, "crate_count": N, "recent_count": M}`
- `GET /api/shelf?kind=crate|recent` → JSON array of album metadata (`index`, `id`, `name`, `artist`, `cover_hash`, `track_count`)
- `GET /api/frame/current?fmt=mono|gray4&orient=landscape|portrait` → binary (`48000` or `96000` bytes), response headers: `X-Frame-Hash`, `X-Frame-Ver`, `Content-Type: application/octet-stream`
- `GET /api/shelf/{kind}/{index}/frame?fmt=mono|gray4&orient=landscape|portrait` → binary (`48000` or `96000` bytes), response headers: `X-Frame-Hash`, `Content-Type: application/octet-stream`
