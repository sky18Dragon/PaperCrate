from __future__ import annotations

import asyncio
import hmac
import json
import logging
import re
import time
from contextlib import asynccontextmanager
from pathlib import Path
from typing import Any, Callable
from urllib.parse import urlparse

from fastapi import FastAPI, HTTPException, Query, Request, Response, WebSocket, WebSocketDisconnect
from fastapi.responses import HTMLResponse

from .config import (
    ADMIN_TOKEN,
    ADVERTISE_IP,
    ASSETS_DIR,
    BRIDGE_PORT,
    DEVICE_TOKEN,
    PREFERRED_IFACE,
)
from .controller import PaperCrateController, StaleShelfError
from .epd_renderer import DEFAULT_PROFILE, DISPLAY_PROFILES, DisplayProfile, validate_profile_format
from .logging_utils import configure_logging
from .network_utils import MdnsManager, list_lan_interfaces, resolve_lan_ip

log = logging.getLogger("papercrate.app")

_ALLOWED_ACTIONS = frozenset({
    "heartbeat",
    "switch_shelf",
    "select_album",
    "play",
    "pause",
    "next_track",
    "prev_track",
    "play_track",
})
_LOOPBACK_HOSTS = frozenset({"127.0.0.1", "::1", "localhost", "[::1]", "testclient", "testserver"})
_MAX_WS_MSG_BYTES = 8192
_SHELF_RETRY_MIN_S = 15.0
_SHELF_RETRY_MAX_S = 300.0


class _WsHub:
    def __init__(self, controller: PaperCrateController) -> None:
        self.clients: set[WebSocket] = set()
        self.loop: asyncio.AbstractEventLoop | None = None
        self.controller = controller

    def add(self, ws: WebSocket) -> None:
        self.clients.add(ws)
        self.controller.set_ws_client_count(len(self.clients))

    def discard(self, ws: WebSocket) -> None:
        self.clients.discard(ws)
        self.controller.set_ws_client_count(len(self.clients))

    async def broadcast(self, payload: dict[str, Any]) -> None:
        dead: list[WebSocket] = []
        payload = dict(payload)
        for ws in list(self.clients):
            try:
                payload["frame_ver"] = self.controller.get_state_dict(_device_id(ws))["frame_ver"]
                await ws.send_text(json.dumps(payload, ensure_ascii=False))
            except Exception:
                dead.append(ws)
        for ws in dead:
            self.discard(ws)

    def schedule_broadcast(self, payload: dict[str, Any]) -> None:
        if self.loop and self.loop.is_running():
            asyncio.run_coroutine_threadsafe(self.broadcast(payload), self.loop)


def _strip_port(host_header: str) -> str:
    raw = host_header.strip().lower()
    if raw.startswith("["):
        end = raw.find("]")
        return raw[: end + 1] if end != -1 else raw
    if ":" in raw:
        return raw.split(":", 1)[0]
    return raw


def _is_loopback_client(host: str | None) -> bool:
    return (host or "").strip().lower() in ("127.0.0.1", "::1", "localhost", "testclient")


def _device_id(conn: Request | WebSocket) -> str | None:
    """Identify a device by LAN address; loopback viewers follow the last reporting device."""
    host = (conn.client.host if conn.client else "").strip().lower()
    return None if host in ("", "127.0.0.1", "::1", "localhost") else host


def _validate_same_origin_headers(request: Request | WebSocket) -> None:
    sec_fetch = (request.headers.get("sec-fetch-site") or "").strip().lower()
    if sec_fetch and sec_fetch not in ("same-origin", "none"):
        raise HTTPException(status_code=403, detail="Cross-site request blocked")
    origin = (request.headers.get("origin") or "").strip()
    if origin:
        parsed = urlparse(origin)
        if _strip_port(parsed.netloc) not in ("127.0.0.1", "localhost", "[::1]"):
            raise HTTPException(status_code=403, detail="Cross-origin request blocked")


def _require_loopback(request: Request, admin_token: str = "", require_admin_token: bool = False) -> None:
    client_host = request.client.host if request.client else ""
    if not _is_loopback_client(client_host):
        raise HTTPException(status_code=403, detail="Loopback access only")

    host_hdr = request.headers.get("host", "")
    if host_hdr and _strip_port(host_hdr) not in _LOOPBACK_HOSTS:
        raise HTTPException(status_code=403, detail="Invalid Host header")

    provided_token = request.headers.get("x-papercrate-admin-token", "")
    token_valid = bool(admin_token) and hmac.compare_digest(provided_token, admin_token)

    if require_admin_token and admin_token and not token_valid:
        raise HTTPException(status_code=403, detail="Invalid or missing admin token")

    if request.method not in ("GET", "HEAD", "OPTIONS") and not token_valid:
        _validate_same_origin_headers(request)


def _require_device_auth(request: Request, device_token: str) -> None:
    if not device_token:
        return
    client_host = request.client.host if request.client else ""
    if _is_loopback_client(client_host):
        return
    provided = request.headers.get("x-papercrate-device-token") or request.query_params.get("token") or ""
    if not hmac.compare_digest(provided, device_token):
        raise HTTPException(status_code=401, detail="Unauthorized device")


def _validate_command_payload(payload: Any) -> dict[str, Any]:
    if not isinstance(payload, dict):
        raise HTTPException(status_code=400, detail="Command payload must be a JSON object")
    action = str(payload.get("action") or "").strip()
    if action not in _ALLOWED_ACTIONS:
        raise HTTPException(status_code=400, detail="Unsupported command action")

    cleaned: dict[str, Any] = {"action": action}
    if "shelf" in payload and payload["shelf"] is not None:
        shelf = str(payload["shelf"]).strip()
        if shelf not in ("crate", "recent"):
            raise HTTPException(status_code=400, detail="Invalid shelf")
        cleaned["shelf"] = shelf
    if "album_index" in payload and payload["album_index"] is not None:
        try:
            idx = int(payload["album_index"])
        except (TypeError, ValueError):
            raise HTTPException(status_code=400, detail="Invalid album_index")
        if idx < -10000 or idx > 10000:
            raise HTTPException(status_code=400, detail="album_index out of range")
        cleaned["album_index"] = idx
    if "shelf_ver" in payload:
        revision = payload["shelf_ver"]
        if type(revision) is not int or not 1 <= revision <= 2_147_483_647:
            raise HTTPException(status_code=400, detail="Invalid shelf_ver")
        cleaned["shelf_ver"] = revision
    if payload.get("cmd_id") is not None:
        cmd_id = payload["cmd_id"]
        if not isinstance(cmd_id, str) or not re.fullmatch(r"[0-9A-Za-z_-]{1,64}", cmd_id):
            raise HTTPException(status_code=400, detail="Invalid cmd_id")
        cleaned["cmd_id"] = cmd_id
    if "posture" in payload and payload["posture"] is not None:
        posture = str(payload["posture"]).strip()
        if len(posture) > 32:
            raise HTTPException(status_code=400, detail="Invalid posture")
        cleaned["posture"] = posture
    if "battery_pct" in payload and payload["battery_pct"] is not None:
        try:
            batt = int(payload["battery_pct"])
        except (TypeError, ValueError):
            raise HTTPException(status_code=400, detail="Invalid battery_pct")
        cleaned["battery_pct"] = max(0, min(100, batt))
    elif "battery_pct" in payload:
        cleaned["battery_pct"] = None
    if "ext_pwr" in payload and payload["ext_pwr"] is not None:
        cleaned["ext_pwr"] = bool(payload["ext_pwr"])
    if "track_index" in payload:
        track = payload["track_index"]
        if type(track) is not int or not 0 <= track <= 10000:
            raise HTTPException(status_code=400, detail="Invalid track_index")
        cleaned["track_index"] = track
    elif action == "play_track":
        raise HTTPException(status_code=400, detail="play_track requires track_index")
    if "autoplay" in payload and payload["autoplay"] is not None:
        if type(payload["autoplay"]) is not bool:
            raise HTTPException(status_code=400, detail="Invalid autoplay")
        cleaned["autoplay"] = payload["autoplay"]
    return cleaned


def _validate_profile_or_400(profile: str, fmt: str) -> DisplayProfile:
    try:
        return validate_profile_format(profile, fmt)
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc))


def _frame_headers(prof: DisplayProfile, frame_hash: str, ver: int, byte_len: int) -> dict[str, str]:
    return {
        "X-Frame-Hash": frame_hash,
        "X-Frame-Ver": str(ver),
        "X-Display-Profile": prof.profile_id,
        "X-Frame-Width": str(prof.wire_width),
        "X-Frame-Height": str(prof.wire_height),
        "X-Frame-Bytes": str(byte_len),
    }


def _get_lan_ip(preferred_iface: str = PREFERRED_IFACE, advertise_ip: str = ADVERTISE_IP) -> str:
    return resolve_lan_ip(preferred_iface=preferred_iface, advertise_ip=advertise_ip)


def create_app(
    controller: PaperCrateController | None = None,
    enable_background: bool = True,
    admin_token: str | None = None,
    device_token: str | None = None,
    assets_dir: Path | None = None,
) -> FastAPI:
    ctrl = controller or PaperCrateController()
    hub = _WsHub(ctrl)
    ctrl.add_listener(hub.schedule_broadcast)

    effective_admin_token = ADMIN_TOKEN if admin_token is None else admin_token
    effective_device_token = DEVICE_TOKEN if device_token is None else device_token
    effective_assets_dir = assets_dir or ASSETS_DIR

    runtime_cfg: dict[str, Any] = {
        "preferred_iface": PREFERRED_IFACE,
        "advertise_ip": ADVERTISE_IP,
        "port": BRIDGE_PORT,
        "started_at": time.time(),
        "started_mono": time.monotonic(),
    }
    mdns = MdnsManager(port=BRIDGE_PORT)

    def current_lan_ip() -> str:
        return resolve_lan_ip(
            preferred_iface=runtime_cfg["preferred_iface"],
            advertise_ip=runtime_cfg["advertise_ip"],
        )

    @asynccontextmanager
    async def lifespan(_: FastAPI):
        hub.loop = asyncio.get_running_loop()
        tasks: list[asyncio.Task[None]] = []
        if enable_background:
            lan_ip = await asyncio.to_thread(current_lan_ip)
            await asyncio.to_thread(mdns.register, lan_ip, runtime_cfg["port"])

            failing: set[str] = set()

            async def _run_step(name: str, step: Callable[[], None]) -> None:
                """Keep the loop alive on errors, logging only the first of consecutive failures."""
                try:
                    await asyncio.to_thread(step)
                    failing.discard(name)
                except Exception:
                    if name not in failing:
                        log.exception("Background %s failed; will keep retrying", name)
                    failing.add(name)

            async def _poll_loop():
                tick = 0
                while True:
                    await _run_step("mirror poll", lambda: ctrl.poll_mirror_once(True))
                    tick += 1
                    if tick % 10 == 0:
                        await _run_step("mDNS upkeep", lambda: mdns.ensure_registered(current_lan_ip()))
                    sleep_s = 2.0 if ctrl.state.mode == "netease_mirror" else 4.0
                    await asyncio.sleep(sleep_s)

            async def _shelf_loop():
                """Load the shelf without delaying readiness, then retry while upstream fails."""
                delay_s = _SHELF_RETRY_MIN_S
                await asyncio.to_thread(ctrl.ncm.wait_ready, 6.0)
                while True:
                    if ctrl.shelf_refresh_needed:
                        try:
                            await asyncio.to_thread(ctrl.refresh_shelves)
                        except Exception:
                            log.exception("Background shelf refresh failed")
                    if ctrl.shelf_refresh_needed:
                        await asyncio.sleep(delay_s)
                        delay_s = min(delay_s * 2, _SHELF_RETRY_MAX_S)
                    else:
                        delay_s = _SHELF_RETRY_MIN_S
                        await asyncio.sleep(delay_s)

            tasks = [asyncio.create_task(_poll_loop()), asyncio.create_task(_shelf_loop())]
        try:
            yield
        finally:
            for task in tasks:
                task.cancel()
            ctrl.player.stop()
            mdns.unregister()

    app = FastAPI(title="PaperCrate Mac Bridge", version="1.1.0", lifespan=lifespan)
    app.state.controller = ctrl
    app.state.mdns = mdns

    favicon_candidates = [
        effective_assets_dir / "favicon.png",
        Path(__file__).resolve().parents[3] / "docs" / "assets" / "favicon.png",
    ]

    @app.get("/favicon.png")
    def favicon(request: Request):
        _require_loopback(request, effective_admin_token)
        for path in favicon_candidates:
            if path.exists():
                return Response(content=path.read_bytes(), media_type="image/png")
        raise HTTPException(status_code=404, detail="Favicon not found")

    @app.get("/", response_class=HTMLResponse)
    def index(request: Request):
        _require_loopback(request, effective_admin_token)
        html = """<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8"/>
<title>PaperCrate Mac Bridge</title>
<link rel="icon" type="image/png" href="/favicon.png" />
<style>
  :root { color-scheme: light dark; }
  body { font-family: -apple-system, BlinkMacSystemFont, sans-serif; max-width: 920px; margin: 28px auto; padding: 0 16px; }
  .row { display: flex; gap: 24px; flex-wrap: wrap; align-items: flex-start; }
  .card { border: 1px solid rgba(127,127,127,0.28); border-radius: 10px; padding: 16px; background: rgba(127,127,127,0.06); }
  button { padding: 8px 14px; border-radius: 6px; border: 1px solid #222; background: #111; color: #fff; cursor: pointer; }
  button.sec { background: transparent; color: inherit; border-color: rgba(127,127,127,0.45); }
  img.epd { border: 2px solid #111; max-width: 480px; width: 100%; background: #fff; }
  .album { display: flex; justify-content: space-between; align-items: center; padding: 8px 0; border-bottom: 1px solid rgba(127,127,127,0.18); gap: 12px; }
  .meta { font-size: 13px; opacity: 0.85; margin-top: 6px; }
</style>
</head>
<body>
  <h2 id="pageHeading"><img src="/favicon.png" alt="" width="30" height="30" style="vertical-align:middle; margin-right:10px; border-radius:7px;" /><span id="headingText">PaperCrate 桌面唱片架控制台</span></h2>
  <div class="row">
    <div class="card" style="flex:1; min-width:300px;">
      <div id="status">Loading...</div>
      <div style="margin-top:12px; display:flex; gap:8px; flex-wrap:wrap;">
        <button id="btnPrev">上一曲</button>
        <button id="btnPlay">播放</button>
        <button id="btnPause">暂停</button>
        <button id="btnNext">下一曲</button>
        <button class="sec" id="btnOrient">横屏/竖屏预览</button>
        <select id="selProfile" aria-label="设备型号" style="padding:7px 10px; border-radius:6px; border:1px solid rgba(127,127,127,0.45); background:transparent; color:inherit;">
          <option value="reterminal-sticky-v1">Sticky 3.97" (4阶灰度)</option>
          <option value="read-pico-v1">小纸 Pico 4.7" (16阶灰度)</option>
        </select>
        <select id="selLang" aria-label="Language" style="padding:7px 10px; border-radius:6px; border:1px solid rgba(127,127,127,0.45); background:transparent; color:inherit;">
          <option value="zh">中文</option>
          <option value="en">English</option>
        </select>
        <button class="sec" id="btnRefresh">刷新专辑库</button>
        <button class="sec" id="btnQr">网易云扫码登录</button>
        <button class="sec" id="btnLogout">退出登录</button>
      </div>
      <div id="qrBox" style="margin-top:12px;"></div>
    </div>
    <div class="card">
      <div><strong id="previewLabel">EPD 实时预览 (4阶灰度)</strong></div>
      <img id="preview" class="epd" src="/api/preview.png?orient=landscape&fmt=gray4&profile=reterminal-sticky-v1" />
    </div>
  </div>
  <div class="card" style="margin-top:20px;">
    <strong id="shelfTitle">私人唱片架</strong>
    <div id="shelfList" style="margin-top:10px;"></div>
  </div>
<script>
const I18N = {
  zh: {
    htmlLang: 'zh-CN',
    title: 'PaperCrate Mac Bridge',
    heading: 'PaperCrate 桌面唱片架控制台',
    btnPrev: '上一曲',
    btnPlay: '播放',
    btnPause: '暂停',
    btnNext: '下一曲',
    btnOrient: '横屏/竖屏预览',
    profileAria: '设备型号',
    profileSticky: 'Sticky 3.97" (4阶灰度)',
    profilePico: '小纸 Pico 4.7" (16阶灰度)',
    langAria: '语言',
    btnRefresh: '刷新专辑库',
    btnQr: '网易云扫码登录',
    btnLogout: '退出登录',
    shelfTitle: '私人唱片架',
    emptyShelf: '暂无专辑',
    playAlbum: '播整张',
    ipLabel: 'Mac 局域网 IP: ',
    modeLabel: '模式: ',
    statusLabel: '状态: ',
    authLabel: '授权: ',
    currentLabel: '当前: ',
    playingText: '❚❚ 播放中',
    pausedText: '▶ 已暂停',
    authLoggedIn: '已登录',
    authGuest: '未登录(公开示例)',
    modes: { album_player: '直接专辑播放', netease_mirror: '网易云桌面端镜像', idle: '待机' },
    previewPico: 'EPD 实时预览 · 小纸 Pico (16阶灰度)',
    previewSticky: 'EPD 实时预览 · Sticky (4阶灰度)',
    qrPrompt: '请用网易云音乐 App 扫码',
    qrSuccess: '登录成功，已同步私人唱片架！'
  },
  en: {
    htmlLang: 'en',
    title: 'PaperCrate Mac Bridge',
    heading: 'PaperCrate Desktop Shelf Console',
    btnPrev: 'Previous',
    btnPlay: 'Play',
    btnPause: 'Pause',
    btnNext: 'Next',
    btnOrient: 'Rotate Preview',
    profileAria: 'Device Profile',
    profileSticky: 'Sticky 3.97" (4-level Gray)',
    profilePico: 'Read Pico 4.7" (16-level Gray)',
    langAria: 'Language',
    btnRefresh: 'Refresh Shelf',
    btnQr: 'NetEase QR Sign-In',
    btnLogout: 'Sign Out',
    shelfTitle: 'Personal Crate',
    emptyShelf: 'No albums',
    playAlbum: 'Play Album',
    ipLabel: 'Mac LAN IP: ',
    modeLabel: 'Mode: ',
    statusLabel: 'Status: ',
    authLabel: 'Auth: ',
    currentLabel: 'Now: ',
    playingText: '❚❚ Playing',
    pausedText: '▶ Paused',
    authLoggedIn: 'Signed In',
    authGuest: 'Guest (Fallback)',
    modes: { album_player: 'Album Player', netease_mirror: 'NetEase Mirror', idle: 'Idle' },
    previewPico: 'EPD Live Preview · Read Pico (16-level Gray)',
    previewSticky: 'EPD Live Preview · Sticky (4-level Gray)',
    qrPrompt: 'Scan with the NetEase Cloud Music app',
    qrSuccess: 'Signed in! Personal crate synced.'
  }
};
let currentLang = 'zh';
let previewOrient = 'landscape';
let previewProfile = 'reterminal-sticky-v1';
function clearNode(node) {
  while (node.firstChild) node.removeChild(node.firstChild);
}
function addTextLine(parent, parts) {
  const div = document.createElement('div');
  for (const p of parts) {
    if (p.bold) {
      const b = document.createElement('b');
      b.textContent = p.bold;
      div.appendChild(b);
    } else if (p.code) {
      const c = document.createElement('code');
      c.textContent = p.code;
      div.appendChild(c);
    } else if (p.text) {
      div.appendChild(document.createTextNode(p.text));
    }
  }
  parent.appendChild(div);
  return div;
}
function applyConsoleLocale(lang) {
  const t = I18N[lang] || I18N.zh;
  document.documentElement.lang = t.htmlLang;
  document.title = t.title;
  document.getElementById('headingText').textContent = t.heading;
  document.getElementById('btnPrev').textContent = t.btnPrev;
  document.getElementById('btnPlay').textContent = t.btnPlay;
  document.getElementById('btnPause').textContent = t.btnPause;
  document.getElementById('btnNext').textContent = t.btnNext;
  document.getElementById('btnOrient').textContent = t.btnOrient;
  const selProfile = document.getElementById('selProfile');
  selProfile.setAttribute('aria-label', t.profileAria);
  for (const opt of selProfile.options) {
    if (opt.value === 'reterminal-sticky-v1') opt.textContent = t.profileSticky;
    if (opt.value === 'read-pico-v1') opt.textContent = t.profilePico;
  }
  const selLang = document.getElementById('selLang');
  selLang.setAttribute('aria-label', t.langAria);
  selLang.value = lang;
  document.getElementById('btnRefresh').textContent = t.btnRefresh;
  document.getElementById('btnQr').textContent = t.btnQr;
  document.getElementById('btnLogout').textContent = t.btnLogout;
  document.getElementById('shelfTitle').textContent = t.shelfTitle;
}
async function refreshUi() {
  const h = await fetch('/api/health').then(r => r.json());
  currentLang = h.language === 'en' ? 'en' : 'zh';
  const t = I18N[currentLang];
  applyConsoleLocale(currentLang);
  const st = h.state || {};
  const statusEl = document.getElementById('status');
  clearNode(statusEl);
  const modeKey = String(st.mode || 'idle');
  const modeText = (t.modes && t.modes[modeKey]) ? t.modes[modeKey] : modeKey;
  addTextLine(statusEl, [
    { bold: t.ipLabel },
    { code: `${h.lan_ip}:${h.port}` },
    { text: ' | ' },
    { bold: t.modeLabel },
    { text: modeText },
    { text: ' | ' },
    { bold: t.statusLabel },
    { text: st.playing ? t.playingText : t.pausedText },
    { text: ' | ' },
    { bold: t.authLabel },
    { text: h.auth ? t.authLoggedIn : t.authGuest },
  ]);
  const line2 = addTextLine(statusEl, [
    { bold: t.currentLabel },
    { text: `${st.track_title || '-'} — ${st.artist || '-'} 《${st.album_name || '-'}》` },
  ]);
  line2.className = 'meta';

  const isPico = previewProfile === 'read-pico-v1';
  const previewFmt = isPico ? 'gray16' : 'gray4';
  document.getElementById('previewLabel').textContent = isPico ? t.previewPico : t.previewSticky;
  document.getElementById('preview').src = `/api/preview.png?orient=${encodeURIComponent(previewOrient)}&fmt=${previewFmt}&profile=${encodeURIComponent(previewProfile)}&t=${Date.now()}`;
  const shelf = await fetch('/api/shelf?kind=crate').then(r => r.json());
  const listEl = document.getElementById('shelfList');
  clearNode(listEl);
  const albums = Array.isArray(shelf.albums) ? shelf.albums : [];
  if (!albums.length) {
    const empty = document.createElement('i');
    empty.textContent = t.emptyShelf;
    listEl.appendChild(empty);
    return;
  }
  for (const a of albums) {
    const row = document.createElement('div');
    row.className = 'album';
    const label = document.createElement('span');
    label.appendChild(document.createTextNode(`[${Number(a.index) + 1}] `));
    const title = document.createElement('b');
    title.textContent = String(a.name || '');
    label.appendChild(title);
    label.appendChild(document.createTextNode(` — ${String(a.artist || '')}`));
    const btn = document.createElement('button');
    btn.className = 'sec';
    btn.textContent = t.playAlbum;
    btn.addEventListener('click', () => playAlbum(Number(a.index), shelf.shelf_ver));
    row.appendChild(label);
    row.appendChild(btn);
    listEl.appendChild(row);
  }
}
async function cmd(action) {
  await fetch('/api/cmd', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({action})});
  setTimeout(refreshUi, 350);
}
async function playAlbum(album_index, shelf_ver) {
  await fetch('/api/cmd', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({action:'select_album', shelf:'crate', album_index, shelf_ver})});
  setTimeout(refreshUi, 500);
}
async function refreshShelf() {
  await fetch('/api/shelf/refresh', {method:'POST'});
  refreshUi();
}
async function logoutAccount() {
  await fetch('/api/auth/logout', {method:'POST'});
  clearNode(document.getElementById('qrBox'));
  refreshUi();
}
async function changeLanguage(lang) {
  await fetch('/api/settings/language', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({language: lang})});
  await refreshUi();
}
let qrTimer = null;
async function startQr() {
  const t = I18N[currentLang] || I18N.zh;
  const data = await fetch('/api/auth/qr/start').then(r => r.json());
  const box = document.getElementById('qrBox');
  clearNode(box);
  const img = document.createElement('img');
  img.width = 180;
  img.src = String(data.qrimg || '');
  const msg = document.createElement('div');
  msg.id = 'qrMsg';
  msg.textContent = t.qrPrompt;
  box.appendChild(img);
  box.appendChild(msg);
  clearInterval(qrTimer);
  qrTimer = setInterval(async () => {
    const chk = await fetch(`/api/auth/qr/check?key=${encodeURIComponent(data.key)}`).then(r => r.json());
    msg.textContent = `${chk.code}: ${chk.message || ''}`;
    if (chk.code === 803) {
      clearInterval(qrTimer);
      clearNode(box);
      const done = document.createElement('b');
      done.textContent = (I18N[currentLang] || I18N.zh).qrSuccess;
      box.appendChild(done);
      refreshUi();
    }
  }, 2000);
}
document.getElementById('btnPrev').addEventListener('click', () => cmd('prev_track'));
document.getElementById('btnPlay').addEventListener('click', () => cmd('play'));
document.getElementById('btnPause').addEventListener('click', () => cmd('pause'));
document.getElementById('btnNext').addEventListener('click', () => cmd('next_track'));
document.getElementById('btnOrient').addEventListener('click', () => { previewOrient = previewOrient === 'landscape' ? 'portrait' : 'landscape'; refreshUi(); });
document.getElementById('selProfile').addEventListener('change', (e) => { previewProfile = e.target.value; refreshUi(); });
document.getElementById('selLang').addEventListener('change', (e) => { changeLanguage(e.target.value); });
document.getElementById('btnRefresh').addEventListener('click', refreshShelf);
document.getElementById('btnQr').addEventListener('click', startQr);
document.getElementById('btnLogout').addEventListener('click', logoutAccount);
refreshUi();
setInterval(refreshUi, 4000);
</script>
</body>
</html>"""
        return HTMLResponse(
            content=html,
            headers={
                "Content-Security-Policy": "default-src 'self'; img-src 'self' data:; style-src 'unsafe-inline'; script-src 'unsafe-inline'",
                "X-Content-Type-Options": "nosniff",
            },
        )

    @app.get("/api/health")
    def health(request: Request):
        _require_device_auth(request, effective_device_token)
        ctrl.record_device_activity(request.client.host if request.client else None, "http")
        st = ctrl.get_state_dict(_device_id(request))
        return {
            "ok": True,
            "lan_ip": current_lan_ip(),
            "port": runtime_cfg["port"],
            "mode": st["mode"],
            "auth": ctrl.has_auth,
            "language": ctrl.get_language(),
            "crate_count": len(ctrl.shelves["crate"]),
            "protocol_version": 2,
            "profiles": list(DISPLAY_PROFILES.keys()),
            "state": st,
        }

    @app.get("/api/capabilities")
    def capabilities(request: Request):
        _require_device_auth(request, effective_device_token)
        ctrl.record_device_activity(request.client.host if request.client else None, "http")
        return ctrl.get_capabilities()

    @app.get("/api/admin/status")
    def admin_status(request: Request):
        _require_loopback(request, effective_admin_token, require_admin_token=True)
        lan_ip = current_lan_ip()
        return {
            "ok": True,
            "uptime_s": round(time.monotonic() - runtime_cfg["started_mono"], 1),
            "lan_ip": lan_ip,
            "port": runtime_cfg["port"],
            "interfaces": list_lan_interfaces(),
            "preferred_iface": runtime_cfg["preferred_iface"],
            "advertise_ip": runtime_cfg["advertise_ip"],
            "mdns": mdns.as_dict(),
            "device": ctrl.get_device_status(),
            "auth": ctrl.has_auth,
            "language": ctrl.get_language(),
            "crate_count": len(ctrl.shelves["crate"]),
            "state": ctrl.get_state_dict(),
            "mirror": ctrl.get_mirror_status(),
            "cache": ctrl.cache_manager.get_stats(),
            "security": {
                "console_loopback_only": True,
                "device_auth_enabled": bool(effective_device_token),
                "ncm_api_loopback_only": True,
            },
        }

    @app.get("/api/admin/cover.png")
    def admin_cover_png(request: Request):
        _require_loopback(request, effective_admin_token, require_admin_token=True)
        png = ctrl.get_current_cover_png()
        if not png:
            raise HTTPException(status_code=404, detail="No cover loaded")
        return Response(content=png, media_type="image/png")

    @app.post("/api/admin/cache/clear")
    def admin_cache_clear(request: Request):
        _require_loopback(request, effective_admin_token, require_admin_token=True)
        removed = ctrl.cache_manager.clear_all()
        return {"ok": True, "removed": removed, "cache": ctrl.cache_manager.get_stats()}

    @app.post("/api/admin/network/refresh")
    def admin_network_refresh(request: Request):
        _require_loopback(request, effective_admin_token, require_admin_token=True)
        lan_ip = current_lan_ip()
        status = mdns.register(lan_ip, runtime_cfg["port"])
        return {
            "ok": True,
            "lan_ip": lan_ip,
            "interfaces": list_lan_interfaces(),
            "mdns": {
                "registered": status.registered,
                "service_name": status.service_name,
                "advertised_ip": status.advertised_ip,
                "port": status.port,
                "error": status.error,
            },
        }

    @app.post("/api/admin/config")
    def admin_update_config(request: Request, payload: dict[str, Any]):
        _require_loopback(request, effective_admin_token, require_admin_token=True)
        if "mirror_enabled" in payload:
            ctrl.set_mirror_enabled(bool(payload["mirror_enabled"]))
        if "preferred_iface" in payload and payload["preferred_iface"] is not None:
            runtime_cfg["preferred_iface"] = str(payload["preferred_iface"]).strip() or "auto"
        if "advertise_ip" in payload and payload["advertise_ip"] is not None:
            runtime_cfg["advertise_ip"] = str(payload["advertise_ip"]).strip()
        if "cache_max_mb" in payload and payload["cache_max_mb"] is not None:
            try:
                ctrl.cache_manager.set_max_mb(int(payload["cache_max_mb"]))
                ctrl.cache_manager.enforce_limit()
            except (TypeError, ValueError):
                raise HTTPException(status_code=400, detail="Invalid cache_max_mb")
        if "log_level" in payload and payload["log_level"] is not None:
            level = str(payload["log_level"]).strip().upper()
            if level in ("DEBUG", "INFO", "WARNING", "ERROR"):
                configure_logging(level=level, enable_file=False)
        if "language" in payload and payload["language"] is not None:
            try:
                ctrl.set_language(str(payload["language"]))
            except ValueError as exc:
                raise HTTPException(status_code=400, detail=str(exc))
        lan_ip = current_lan_ip()
        mdns.ensure_registered(lan_ip)
        return {
            "ok": True,
            "lan_ip": lan_ip,
            "language": ctrl.get_language(),
            "mirror": ctrl.get_mirror_status(),
            "mdns": mdns.as_dict(),
            "cache": ctrl.cache_manager.get_stats(),
        }

    @app.post("/api/settings/language")
    def settings_set_language(request: Request, payload: dict[str, Any]):
        _require_loopback(request, effective_admin_token)
        raw_lang = payload.get("language") if isinstance(payload, dict) else None
        if raw_lang is None or not str(raw_lang).strip():
            raise HTTPException(status_code=400, detail="Missing language")
        try:
            lang = ctrl.set_language(str(raw_lang))
        except ValueError as exc:
            raise HTTPException(status_code=400, detail=str(exc))
        return {"ok": True, "language": lang, "frame_ver": ctrl.state.frame_ver}

    @app.get("/api/auth/qr/start")
    def auth_qr_start(request: Request):
        _require_loopback(request, effective_admin_token)
        try:
            return ctrl.ncm.qr_start()
        except Exception as exc:
            raise HTTPException(status_code=502, detail=str(exc))

    @app.get("/api/auth/qr/check")
    def auth_qr_check(request: Request, key: str = Query(..., min_length=1, max_length=256)):
        _require_loopback(request, effective_admin_token)
        try:
            res = ctrl.ncm.qr_check(key)
        except Exception as exc:
            raise HTTPException(status_code=502, detail=str(exc))
        if int(res.get("code", 0)) == 803 and res.get("cookie"):
            ctrl.save_cookie(res["cookie"])
            ctrl.refresh_shelves()
        return {"code": res.get("code", 0), "message": res.get("message", "")}

    @app.post("/api/auth/logout")
    def auth_logout(request: Request):
        _require_loopback(request, effective_admin_token)
        return ctrl.logout()

    @app.post("/api/shelf/refresh")
    def shelf_refresh(request: Request):
        _require_loopback(request, effective_admin_token)
        return {"ok": True, "counts": ctrl.refresh_shelves()}

    @app.get("/api/shelf")
    def shelf_list(request: Request, kind: str = Query("crate", pattern="^crate$")):
        _require_device_auth(request, effective_device_token)
        ctrl.record_device_activity(request.client.host if request.client else None, "http")
        return ctrl.get_shelf_snapshot(kind)

    @app.post("/api/cmd")
    def http_cmd(request: Request, payload: dict[str, Any]):
        _validate_same_origin_headers(request)
        _require_device_auth(request, effective_device_token)
        validated = _validate_command_payload(payload)
        ctrl.record_device_activity(request.client.host if request.client else None, "http")
        return ctrl.handle_command(validated, _device_id(request))

    @app.get("/api/frame/current")
    def frame_current(
        request: Request,
        fmt: str = Query("gray4"),
        orient: str = Query("landscape", pattern="^(landscape|portrait)$"),
        profile: str = Query(DEFAULT_PROFILE),
    ):
        _require_device_auth(request, effective_device_token)
        prof = _validate_profile_or_400(profile, fmt)
        ctrl.record_device_activity(request.client.host if request.client else None, "http")
        raw, frame_hash, ver = ctrl.render_frame_bytes(
            fmt=fmt, orient=orient, profile=prof.profile_id, device_id=_device_id(request)
        )
        return Response(
            content=raw,
            media_type="application/octet-stream",
            headers=_frame_headers(prof, frame_hash, ver, len(raw)),
        )

    @app.get("/api/shelf/{kind}/{index}/frame")
    def frame_shelf_item(
        request: Request,
        kind: str,
        index: int,
        fmt: str = Query("mono"),
        orient: str = Query("landscape", pattern="^(landscape|portrait)$"),
        profile: str = Query(DEFAULT_PROFILE),
        shelf_ver: int | None = Query(None, ge=1, le=2_147_483_647),
    ):
        _require_device_auth(request, effective_device_token)
        if kind != "crate":
            raise HTTPException(status_code=400, detail="Invalid shelf kind")
        prof = _validate_profile_or_400(profile, fmt)
        ctrl.record_device_activity(request.client.host if request.client else None, "http")
        try:
            raw, frame_hash, ver = ctrl.render_frame_bytes(
                fmt=fmt,
                orient=orient,
                shelf_kind=kind,
                index=index,
                profile=prof.profile_id,
                shelf_ver=shelf_ver,
                device_id=_device_id(request),
            )
        except StaleShelfError:
            raise HTTPException(status_code=409, detail="Shelf changed")
        return Response(
            content=raw,
            media_type="application/octet-stream",
            headers=_frame_headers(prof, frame_hash, ver, len(raw)),
        )

    @app.get("/api/preview.png")
    def preview_png(
        request: Request,
        orient: str = Query("landscape", pattern="^(landscape|portrait)$"),
        fmt: str | None = Query(None),
        profile: str = Query(DEFAULT_PROFILE),
    ):
        _require_loopback(request, effective_admin_token)
        try:
            png = ctrl.render_preview_png(orient=orient, fmt=fmt, profile=profile)
        except ValueError as exc:
            raise HTTPException(status_code=400, detail=str(exc))
        return Response(content=png, media_type="image/png")

    @app.websocket("/ws")
    async def ws_endpoint(ws: WebSocket):
        # Browsers do not apply CORS to WebSockets, and loopback clients need no device token.
        try:
            _validate_same_origin_headers(ws)
        except HTTPException:
            await ws.close(code=1008)
            return
        if effective_device_token:
            client_host = ws.client.host if ws.client else ""
            if not _is_loopback_client(client_host):
                provided = ws.headers.get("x-papercrate-device-token") or ws.query_params.get("token") or ""
                if not hmac.compare_digest(provided, effective_device_token):
                    await ws.close(code=1008)
                    return

        await ws.accept()
        hub.add(ws)
        ctrl.record_device_activity(ws.client.host if ws.client else None, "ws")
        try:
            await ws.send_text(json.dumps(ctrl.get_state_dict(_device_id(ws)), ensure_ascii=False))
            while True:
                msg = await ws.receive_text()
                if len(msg.encode("utf-8", errors="ignore")) > _MAX_WS_MSG_BYTES:
                    await ws.close(code=1009)
                    break
                try:
                    raw_data = json.loads(msg)
                    data = _validate_command_payload(raw_data)
                except Exception:
                    await ws.send_text(json.dumps({"type": "error", "detail": "Invalid command"}))
                    continue
                ctrl.record_device_activity(ws.client.host if ws.client else None, "ws")
                state = await asyncio.to_thread(ctrl.handle_command, data, _device_id(ws))
                await ws.send_text(json.dumps(state, ensure_ascii=False))
        except WebSocketDisconnect:
            pass
        finally:
            hub.discard(ws)

    return app


app = create_app()
