from __future__ import annotations

import asyncio
import ipaddress
import json
import socket
import subprocess
from contextlib import asynccontextmanager
from pathlib import Path
from typing import Any

from fastapi import FastAPI, HTTPException, Query, Response, WebSocket, WebSocketDisconnect
from fastapi.responses import HTMLResponse

from .config import BRIDGE_PORT
from .controller import PaperCrateController


class _WsHub:
    def __init__(self) -> None:
        self.clients: set[WebSocket] = set()
        self.loop: asyncio.AbstractEventLoop | None = None

    async def broadcast(self, payload: dict[str, Any]) -> None:
        dead: list[WebSocket] = []
        text = json.dumps(payload, ensure_ascii=False)
        for ws in list(self.clients):
            try:
                await ws.send_text(text)
            except Exception:
                dead.append(ws)
        for ws in dead:
            self.clients.discard(ws)

    def schedule_broadcast(self, payload: dict[str, Any]) -> None:
        if self.loop and self.loop.is_running():
            asyncio.run_coroutine_threadsafe(self.broadcast(payload), self.loop)


def _is_usable_lan_ip(ip: str) -> bool:
    try:
        addr = ipaddress.IPv4Address(ip)
    except ipaddress.AddressValueError:
        return False
    if addr.is_loopback or addr.is_link_local or addr in ipaddress.IPv4Network("198.18.0.0/15"):
        return False
    return True


def _get_iface_ipv4(iface: str) -> str | None:
    try:
        res = subprocess.run(
            ["ipconfig", "getifaddr", iface],
            capture_output=True,
            text=True,
            timeout=1.0,
            check=False,
        )
        ip = res.stdout.strip()
        if _is_usable_lan_ip(ip):
            return ip
    except Exception:
        pass
    return None


def _get_lan_ip() -> str:
    try:
        res = subprocess.run(
            ["route", "-n", "get", "default"],
            capture_output=True,
            text=True,
            timeout=1.0,
            check=False,
        )
        for line in res.stdout.splitlines():
            line = line.strip()
            if line.startswith("interface:"):
                iface = line.split(":", 1)[1].strip()
                if iface and not iface.startswith("utun"):
                    ip = _get_iface_ipv4(iface)
                    if ip:
                        return ip
    except Exception:
        pass

    for idx in range(16):
        ip = _get_iface_ipv4(f"en{idx}")
        if ip:
            return ip

    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("10.255.255.255", 1))
        ip = s.getsockname()[0]
        s.close()
        if _is_usable_lan_ip(ip):
            return ip
    except Exception:
        pass
    return "127.0.0.1"


def _register_mdns(port: int):
    try:
        from zeroconf import ServiceInfo, Zeroconf

        hostname = socket.gethostname()
        ip = _get_lan_ip()
        zc = Zeroconf()
        info = ServiceInfo(
            "_papercrate._tcp.local.",
            f"PaperCrate-{hostname}._papercrate._tcp.local.",
            addresses=[socket.inet_aton(ip)],
            port=port,
            properties={b"ver": b"1", b"proto": b"ws+http"},
        )
        zc.register_service(info)
        return zc, info
    except Exception:
        return None, None


def create_app(controller: PaperCrateController | None = None, enable_background: bool = True) -> FastAPI:
    ctrl = controller or PaperCrateController()
    hub = _WsHub()
    ctrl.add_listener(hub.schedule_broadcast)

    @asynccontextmanager
    async def lifespan(_: FastAPI):
        hub.loop = asyncio.get_running_loop()
        zc_tuple = (None, None)
        poll_task = None
        if enable_background:
            await asyncio.to_thread(ctrl.ncm.wait_ready, 6.0)
            await asyncio.to_thread(ctrl.refresh_shelves)
            zc_tuple = _register_mdns(BRIDGE_PORT)

            async def _poll_loop():
                while True:
                    await asyncio.to_thread(ctrl.poll_mirror_once)
                    await asyncio.sleep(1.0)

            poll_task = asyncio.create_task(_poll_loop())
        try:
            yield
        finally:
            if poll_task:
                poll_task.cancel()
            ctrl.player.stop()
            zc, info = zc_tuple
            if zc and info:
                try:
                    zc.unregister_service(info)
                    zc.close()
                except Exception:
                    pass

    app = FastAPI(title="PaperCrate Mac Bridge", version="0.1.0", lifespan=lifespan)
    app.state.controller = ctrl
    favicon_path = Path(__file__).resolve().parents[3] / "docs" / "assets" / "favicon.png"

    @app.get("/favicon.png")
    def favicon():
        if not favicon_path.exists():
            raise HTTPException(status_code=404, detail="Favicon not found")
        return Response(content=favicon_path.read_bytes(), media_type="image/png")

    @app.get("/", response_class=HTMLResponse)
    def index():
        return """<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8"/>
<title>PaperCrate Mac Bridge</title>
<link rel="icon" type="image/png" href="/favicon.png" />
<style>
  body { font-family: -apple-system, sans-serif; max-width: 920px; margin: 28px auto; padding: 0 16px; color: #111; }
  .row { display: flex; gap: 24px; flex-wrap: wrap; align-items: flex-start; }
  .card { border: 1px solid #ddd; border-radius: 10px; padding: 16px; background: #fafafa; }
  button { padding: 8px 14px; border-radius: 6px; border: 1px solid #222; background: #111; color: #fff; cursor: pointer; }
  button.sec { background: #fff; color: #111; }
  img.epd { border: 2px solid #111; max-width: 480px; width: 100%; background: #fff; }
  .album { display: flex; justify-content: space-between; padding: 8px 0; border-bottom: 1px solid #eee; gap: 12px; }
</style>
</head>
<body>
  <h2><img src="/favicon.png" alt="" width="30" height="30" style="vertical-align:middle; margin-right:10px; border-radius:7px;" />PaperCrate 桌面唱片架控制台</h2>
  <div class="row">
    <div class="card" style="flex:1; min-width:300px;">
      <div id="status">Loading...</div>
      <div style="margin-top:12px; display:flex; gap:8px; flex-wrap:wrap;">
        <button onclick="cmd('prev_track')">上一曲</button>
        <button onclick="cmd('play')">播放</button>
        <button onclick="cmd('pause')">暂停</button>
        <button onclick="cmd('next_track')">下一曲</button>
        <button class="sec" onclick="toggleOrient()">横屏/竖屏预览</button>
        <button class="sec" onclick="refreshShelf()">刷新专辑库</button>
        <button class="sec" onclick="startQr()">网易云扫码登录</button>
      </div>
      <div id="qrBox" style="margin-top:12px;"></div>
    </div>
    <div class="card">
      <div><strong>EPD 实时预览 (4阶灰度)</strong></div>
      <img id="preview" class="epd" src="/api/preview.png?orient=landscape&fmt=gray4" />
    </div>
  </div>
  <div class="card" style="margin-top:20px;">
    <strong>私人唱片架</strong>
    <div id="shelfList" style="margin-top:10px;"></div>
  </div>
<script>
let previewOrient = 'landscape';
function toggleOrient() {
  previewOrient = previewOrient === 'landscape' ? 'portrait' : 'landscape';
  refreshUi();
}
async function refreshUi() {
  const h = await fetch('/api/health').then(r => r.json());
  const st = h.state;
  document.getElementById('status').innerHTML =
    `<div><b>Mac 局域网 IP:</b> <code>${h.lan_ip}:${h.port}</code> | <b>模式:</b> ${st.mode} | <b>状态:</b> ${st.playing ? '▶ 播放中' : '❚❚ 已暂停'} | <b>授权:</b> ${h.auth ? '已登录' : '未登录(公开示例)'}</div>` +
    `<div style="margin-top:6px;"><b>当前:</b> ${st.track_title || '-'} — ${st.artist || '-'} 《${st.album_name || '-'}》</div>`;
  document.getElementById('preview').src = `/api/preview.png?orient=${previewOrient}&fmt=gray4&t=${Date.now()}`;
  const shelf = await fetch('/api/shelf?kind=crate').then(r => r.json());
  document.getElementById('shelfList').innerHTML = shelf.albums.map(a =>
    `<div class="album"><span>[${a.index+1}] <b>${a.name}</b> — ${a.artist}</span>` +
    `<button class="sec" onclick="playAlbum(${a.index})">播整张</button></div>`
  ).join('') || '<i>暂无专辑</i>';
}
async function cmd(action) {
  await fetch('/api/cmd', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({action})});
  setTimeout(refreshUi, 350);
}
async function playAlbum(album_index) {
  await fetch('/api/cmd', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({action:'select_album', shelf:'crate', album_index})});
  setTimeout(refreshUi, 500);
}
async function refreshShelf() {
  await fetch('/api/shelf/refresh', {method:'POST'});
  refreshUi();
}
let qrTimer = null;
async function startQr() {
  const data = await fetch('/api/auth/qr/start').then(r => r.json());
  document.getElementById('qrBox').innerHTML = `<img src="${data.qrimg}" width="180"/><div id="qrMsg">请用网易云音乐 App 扫码</div>`;
  clearInterval(qrTimer);
  qrTimer = setInterval(async () => {
    const chk = await fetch(`/api/auth/qr/check?key=${encodeURIComponent(data.key)}`).then(r => r.json());
    document.getElementById('qrMsg').innerText = `${chk.code}: ${chk.message || ''}`;
    if (chk.code === 803) {
      clearInterval(qrTimer);
      document.getElementById('qrBox').innerHTML = '<b>登录成功，已同步私人唱片架！</b>';
      refreshUi();
    }
  }, 2000);
}
refreshUi();
setInterval(refreshUi, 4000);
</script>
</body>
</html>"""

    @app.get("/api/health")
    def health():
        st = ctrl.get_state_dict()
        return {
            "ok": True,
            "lan_ip": _get_lan_ip(),
            "port": BRIDGE_PORT,
            "mode": st["mode"],
            "auth": ctrl.has_auth,
            "crate_count": len(ctrl.shelves["crate"]),
            "state": st,
        }

    @app.get("/api/auth/qr/start")
    def auth_qr_start():
        try:
            return ctrl.ncm.qr_start()
        except Exception as exc:
            raise HTTPException(status_code=502, detail=str(exc))

    @app.get("/api/auth/qr/check")
    def auth_qr_check(key: str = Query(...)):
        try:
            res = ctrl.ncm.qr_check(key)
        except Exception as exc:
            raise HTTPException(status_code=502, detail=str(exc))
        if int(res.get("code", 0)) == 803 and res.get("cookie"):
            ctrl.save_cookie(res["cookie"])
            ctrl.refresh_shelves()
        return {"code": res.get("code", 0), "message": res.get("message", "")}

    @app.post("/api/shelf/refresh")
    def shelf_refresh():
        return {"ok": True, "counts": ctrl.refresh_shelves()}

    @app.get("/api/shelf")
    def shelf_list(kind: str = Query("crate", pattern="^crate$")):
        return {"kind": kind, "albums": ctrl.get_shelf(kind)}

    @app.post("/api/cmd")
    def http_cmd(payload: dict[str, Any]):
        return ctrl.handle_command(payload)

    @app.get("/api/frame/current")
    def frame_current(
        fmt: str = Query("gray4", pattern="^(mono|gray4)$"),
        orient: str = Query("landscape", pattern="^(landscape|portrait)$"),
    ):
        raw, frame_hash, ver = ctrl.render_frame_bytes(fmt=fmt, orient=orient)
        return Response(
            content=raw,
            media_type="application/octet-stream",
            headers={"X-Frame-Hash": frame_hash, "X-Frame-Ver": str(ver)},
        )

    @app.get("/api/shelf/{kind}/{index}/frame")
    def frame_shelf_item(
        kind: str,
        index: int,
        fmt: str = Query("mono", pattern="^(mono|gray4)$"),
        orient: str = Query("landscape", pattern="^(landscape|portrait)$"),
    ):
        if kind != "crate":
            raise HTTPException(status_code=400, detail="Invalid shelf kind")
        raw, frame_hash, ver = ctrl.render_frame_bytes(fmt=fmt, orient=orient, shelf_kind=kind, index=index)
        return Response(
            content=raw,
            media_type="application/octet-stream",
            headers={"X-Frame-Hash": frame_hash, "X-Frame-Ver": str(ver)},
        )

    @app.get("/api/preview.png")
    def preview_png(
        orient: str = Query("landscape", pattern="^(landscape|portrait)$"),
        fmt: str = Query("gray4", pattern="^(mono|gray4)$"),
    ):
        return Response(content=ctrl.render_preview_png(orient=orient, fmt=fmt), media_type="image/png")

    @app.websocket("/ws")
    async def ws_endpoint(ws: WebSocket):
        await ws.accept()
        hub.clients.add(ws)
        try:
            await ws.send_text(json.dumps(ctrl.get_state_dict(), ensure_ascii=False))
            while True:
                msg = await ws.receive_text()
                data = json.loads(msg)
                state = await asyncio.to_thread(ctrl.handle_command, data)
                await ws.send_text(json.dumps(state, ensure_ascii=False))
        except WebSocketDisconnect:
            pass
        finally:
            hub.clients.discard(ws)

    return app


app = create_app()
