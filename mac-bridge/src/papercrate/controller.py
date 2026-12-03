from __future__ import annotations

import hashlib
import json
import threading
import time
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any, Callable

import httpx

from .album_player import AlbumPlayer, TrackItem
from .config import COOKIE_FILE, COVER_CACHE_DIR, DEFAULT_FALLBACK_ALBUM_IDS, NCM_API_URL
from .epd_renderer import RenderModel, render_bsp_payload, render_card_image
from .media_mirror import MediaMirror


@dataclass
class AlbumEntry:
    id: str
    name: str
    artist: str
    pic_url: str
    track_count: int = 0


@dataclass
class PlaybackState:
    type: str = "state"
    mode: str = "idle"          # "album_player" | "netease_mirror" | "idle"
    playing: bool = False
    shelf: str = "crate"        # "crate" | "recent"
    album_index: int = 0
    album_count: int = 0
    album_id: str = ""
    album_name: str = ""
    track_title: str = ""
    artist: str = ""
    track_index: int = 0
    track_count: int = 0
    cover_hash: str = ""
    frame_ver: int = 1


class NcmClient:
    """HTTP client talking to local Node @neteasecloudmusicapienhanced/api wrapper."""

    def __init__(self, base_url: str = NCM_API_URL) -> None:
        self.base_url = base_url.rstrip("/")

    def wait_ready(self, timeout_s: float = 6.0) -> bool:
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            try:
                with httpx.Client(timeout=1.0) as c:
                    r = c.get(f"{self.base_url}/health")
                    if r.status_code == 200:
                        return True
            except Exception:
                pass
            time.sleep(0.2)
        return False

    def _headers(self, cookie: str | None) -> dict[str, str]:
        return {"X-NCM-Cookie": cookie} if cookie else {}

    def qr_start(self) -> dict[str, Any]:
        with httpx.Client(timeout=10.0) as c:
            r = c.get(f"{self.base_url}/qr/start")
            r.raise_for_status()
            return r.json()

    def qr_check(self, key: str) -> dict[str, Any]:
        with httpx.Client(timeout=10.0) as c:
            r = c.get(f"{self.base_url}/qr/check", params={"key": key})
            r.raise_for_status()
            return r.json()

    def get_crate(self, cookie: str, limit: int = 30) -> list[AlbumEntry]:
        with httpx.Client(timeout=12.0) as c:
            r = c.get(f"{self.base_url}/crate", params={"limit": limit}, headers=self._headers(cookie))
            r.raise_for_status()
            return [
                AlbumEntry(
                    id=a["id"],
                    name=a["name"],
                    artist=a["artist"],
                    pic_url=a.get("picUrl", ""),
                    track_count=int(a.get("trackCount", 0)),
                )
                for a in r.json().get("albums", [])
            ]

    def get_recent(self, cookie: str, limit: int = 20) -> list[AlbumEntry]:
        with httpx.Client(timeout=12.0) as c:
            r = c.get(f"{self.base_url}/recent", params={"limit": limit}, headers=self._headers(cookie))
            r.raise_for_status()
            return [
                AlbumEntry(
                    id=a["id"],
                    name=a["name"],
                    artist=a["artist"],
                    pic_url=a.get("picUrl", ""),
                    track_count=int(a.get("trackCount", 0)),
                )
                for a in r.json().get("albums", [])
            ]

    def get_album(self, album_id: str, cookie: str | None = None) -> tuple[AlbumEntry, list[TrackItem]]:
        with httpx.Client(timeout=12.0) as c:
            r = c.get(f"{self.base_url}/album/{album_id}", headers=self._headers(cookie))
            r.raise_for_status()
            data = r.json()
            a = data["album"]
            album = AlbumEntry(
                id=a["id"],
                name=a["name"],
                artist=a["artist"],
                pic_url=a.get("picUrl", ""),
                track_count=int(a.get("trackCount", 0)),
            )
            tracks = [
                TrackItem(
                    id=t["id"],
                    name=t["name"],
                    artist=t["artist"],
                    duration_ms=int(t.get("durationMs", 0)),
                )
                for t in data.get("tracks", [])
            ]
            return album, tracks

    def get_song_url(self, song_id: str, cookie: str | None = None) -> tuple[str, str] | None:
        with httpx.Client(timeout=12.0) as c:
            r = c.get(f"{self.base_url}/song/url", params={"id": song_id}, headers=self._headers(cookie))
            if r.status_code != 200:
                return None
            data = r.json()
            url = data.get("url")
            if not url:
                return None
            return str(url), str(data.get("type", "mp3"))


class PaperCrateController:
    def __init__(
        self,
        ncm: NcmClient | None = None,
        mirror: MediaMirror | None = None,
        player: AlbumPlayer | None = None,
        cookie_file: Path = COOKIE_FILE,
    ) -> None:
        self.ncm = ncm or NcmClient()
        self.mirror = mirror or MediaMirror()
        self.cookie_file = cookie_file
        self._cookie = self._load_cookie()
        self._lock = threading.RLock()
        self._listeners: list[Callable[[dict[str, Any]], None]] = []

        self.shelves: dict[str, list[AlbumEntry]] = {"crate": [], "recent": []}
        self.state = PlaybackState()
        self._current_cover: bytes | None = None
        self._loaded_album_id: str = ""
        self._device_telemetry: dict[str, Any] = {}

        self.player = player or AlbumPlayer(
            resolve_url=lambda tid: self.ncm.get_song_url(tid, self._cookie),
            on_track_change=self._on_player_track_change,
        )

    def _load_cookie(self) -> str:
        if self.cookie_file.exists():
            try:
                return str(json.loads(self.cookie_file.read_text("utf-8")).get("cookie", ""))
            except Exception:
                return ""
        return ""

    def save_cookie(self, cookie: str) -> None:
        self._cookie = cookie
        self.cookie_file.parent.mkdir(parents=True, exist_ok=True)
        self.cookie_file.write_text(json.dumps({"cookie": cookie}), encoding="utf-8")

    @property
    def has_auth(self) -> bool:
        return bool(self._cookie)

    def add_listener(self, cb: Callable[[dict[str, Any]], None]) -> None:
        with self._lock:
            self._listeners.append(cb)

    def remove_listener(self, cb: Callable[[dict[str, Any]], None]) -> None:
        with self._lock:
            self._listeners = [x for x in self._listeners if x is not cb]

    def _emit_state(self) -> None:
        payload = self.get_state_dict()
        with self._lock:
            listeners = list(self._listeners)
        for cb in listeners:
            try:
                cb(payload)
            except Exception:
                pass

    def get_state_dict(self) -> dict[str, Any]:
        with self._lock:
            return asdict(self.state)

    def _hash_bytes(self, data: bytes | None) -> str:
        if not data:
            return ""
        return hashlib.sha1(data).hexdigest()[:12]

    def _fetch_cover_bytes(self, album: AlbumEntry) -> bytes | None:
        if not album.id:
            return None
        cache_path = COVER_CACHE_DIR / f"album_{album.id}.jpg"
        if cache_path.exists() and cache_path.stat().st_size > 256:
            return cache_path.read_bytes()
        if not album.pic_url:
            return None
        try:
            url = f"{album.pic_url}?param=500y500" if "?" not in album.pic_url else album.pic_url
            with httpx.Client(timeout=10.0, follow_redirects=True) as c:
                r = c.get(url)
                r.raise_for_status()
                cache_path.write_bytes(r.content)
                return r.content
        except Exception:
            return None

    def refresh_shelves(self) -> dict[str, int]:
        crate: list[AlbumEntry] = []
        recent: list[AlbumEntry] = []
        if self._cookie:
            try:
                crate = self.ncm.get_crate(self._cookie)
            except Exception:
                crate = []
            try:
                recent = self.ncm.get_recent(self._cookie)
            except Exception:
                recent = []

        if not crate:
            for aid in DEFAULT_FALLBACK_ALBUM_IDS:
                try:
                    album, _ = self.ncm.get_album(aid, self._cookie)
                    crate.append(album)
                except Exception:
                    continue

        with self._lock:
            self.shelves["crate"] = crate
            self.shelves["recent"] = recent
            active_list = self.shelves.get(self.state.shelf, crate)
            self.state.album_count = len(active_list)
            if self.state.mode == "idle" and active_list and not self.state.album_id:
                first = active_list[0]
                self.state.album_index = 0
                self.state.album_id = first.id
                self.state.album_name = first.name
                self.state.artist = first.artist
                self.state.track_title = first.name
                self.state.track_count = first.track_count
                self._current_cover = self._fetch_cover_bytes(first)
                self.state.cover_hash = self._hash_bytes(self._current_cover)
                self.state.frame_ver += 1
        self._emit_state()
        return {"crate": len(crate), "recent": len(recent)}

    def get_shelf(self, kind: str) -> list[dict[str, Any]]:
        with self._lock:
            items = self.shelves.get(kind, [])
            return [
                {
                    "index": i,
                    "id": a.id,
                    "name": a.name,
                    "artist": a.artist,
                    "track_count": a.track_count,
                    "cover_hash": self._hash_bytes(a.pic_url.encode("utf-8")) if a.pic_url else "",
                }
                for i, a in enumerate(items)
            ]

    def _on_player_track_change(self, track_idx: int, playing: bool) -> None:
        with self._lock:
            if self.state.mode != "album_player":
                return
            tracks = self.player.tracks
            self.state.track_index = track_idx
            self.state.playing = playing
            if 0 <= track_idx < len(tracks):
                self.state.track_title = tracks[track_idx].name
                self.state.artist = tracks[track_idx].artist
            self.state.frame_ver += 1
        self._emit_state()

    def select_album(self, shelf: str, index: int, autoplay: bool = True) -> dict[str, Any]:
        with self._lock:
            items = self.shelves.get(shelf) or self.shelves["crate"]
            if not items:
                return self.get_state_dict()
            idx = index % len(items)
            album = items[idx]

        try:
            full_album, tracks = self.ncm.get_album(album.id, self._cookie)
        except Exception:
            full_album, tracks = album, []

        cover = self._fetch_cover_bytes(full_album)
        if autoplay:
            # Pause desktop NetEase client if currently playing externally
            snap = self.mirror.get_snapshot()
            if snap and snap.active_netease and snap.playing:
                self.mirror.send_command("pause")
            started = self.player.start_album(tracks, start_index=0) if tracks else False
            loaded_id = full_album.id if started else ""
        else:
            self.player.stop()
            started = False
            loaded_id = ""

        with self._lock:
            self.state.mode = "album_player"
            self.state.shelf = shelf if shelf in self.shelves else "crate"
            self.state.album_index = idx
            self.state.album_count = len(self.shelves.get(self.state.shelf, []))
            self.state.album_id = full_album.id
            self.state.album_name = full_album.name
            self.state.track_index = 0
            self.state.track_count = len(tracks)
            self.state.track_title = tracks[0].name if tracks else full_album.name
            self.state.artist = tracks[0].artist if tracks else full_album.artist
            self.state.playing = started
            self._loaded_album_id = loaded_id
            self._current_cover = cover
            self.state.cover_hash = self._hash_bytes(cover)
            self.state.frame_ver += 1

        self._emit_state()
        return self.get_state_dict()

    def poll_mirror_once(self) -> None:
        snap = self.mirror.get_snapshot()
        if snap is None or not snap.active_netease:
            return

        changed = False
        if snap.playing:
            if self.state.mode == "album_player":
                self.player.stop()
            cover_hash = self._hash_bytes(snap.artwork_bytes) if snap.artwork_bytes else self.state.cover_hash
            with self._lock:
                if (
                    self.state.mode != "netease_mirror"
                    or not self.state.playing
                    or self.state.track_title != snap.title
                    or self.state.artist != snap.artist
                    or self.state.album_name != snap.album
                    or (snap.artwork_bytes and cover_hash != self.state.cover_hash)
                ):
                    self.state.mode = "netease_mirror"
                    self.state.playing = True
                    self.state.track_title = snap.title
                    self.state.artist = snap.artist
                    self.state.album_name = snap.album
                    self.state.track_count = 0
                    self.state.track_index = 0
                    if snap.artwork_bytes:
                        self._current_cover = snap.artwork_bytes
                        self.state.cover_hash = cover_hash
                    self.state.frame_ver += 1
                    changed = True
        else:
            with self._lock:
                if self.state.mode == "netease_mirror" and self.state.playing:
                    self.state.playing = False
                    self.state.frame_ver += 1
                    changed = True

        if changed:
            self._emit_state()

    def handle_command(self, cmd: dict[str, Any]) -> dict[str, Any]:
        action = str(cmd.get("action") or "")
        if "posture" in cmd or "battery_pct" in cmd or "ext_pwr" in cmd:
            with self._lock:
                self._device_telemetry = {
                    "posture": cmd.get("posture"),
                    "battery_pct": cmd.get("battery_pct"),
                    "ext_pwr": cmd.get("ext_pwr"),
                }

        if action == "heartbeat":
            return self.get_state_dict()

        if action == "select_album":
            shelf = str(cmd.get("shelf") or self.state.shelf)
            index = int(cmd.get("album_index", 0))
            autoplay = cmd.get("posture") != "portrait"
            return self.select_album(shelf, index, autoplay=autoplay)

        if action == "switch_shelf":
            if self.state.mode == "album_player":
                self.player.stop()
            with self._lock:
                new_shelf = "recent" if self.state.shelf == "crate" else "crate"
                items = self.shelves.get(new_shelf, [])
                self.state.shelf = new_shelf
                self.state.album_index = 0
                self.state.album_count = len(items)
                if self.state.mode == "album_player":
                    self.state.playing = False
                    self._loaded_album_id = ""
                if items and self.state.mode != "netease_mirror":
                    a = items[0]
                    self.state.album_id = a.id
                    self.state.album_name = a.name
                    self.state.artist = a.artist
                    self.state.track_title = a.name
                    self.state.track_index = 0
                    self.state.track_count = a.track_count
                    self._current_cover = self._fetch_cover_bytes(a)
                    self.state.cover_hash = self._hash_bytes(self._current_cover)
                self.state.frame_ver += 1
            self._emit_state()
            return self.get_state_dict()

        if action in ("play", "pause", "next_track", "prev_track"):
            mode = self.state.mode
            if mode == "netease_mirror":
                self.mirror.send_command(action)
                if action in ("play", "pause"):
                    with self._lock:
                        self.state.playing = (action == "play")
                        self.state.frame_ver += 1
                    self._emit_state()
                else:
                    self.poll_mirror_once()
                return self.get_state_dict()

            if action == "play":
                target_shelf = str(cmd.get("shelf") or self.state.shelf)
                raw_index = cmd.get("album_index")
                target_index = int(raw_index) if raw_index is not None else self.state.album_index
                if (
                    mode == "album_player"
                    and target_shelf == self.state.shelf
                    and target_index == self.state.album_index
                    and self._loaded_album_id == self.state.album_id
                    and self._loaded_album_id
                ):
                    if self.player.resume():
                        with self._lock:
                            self.state.playing = True
                            self.state.frame_ver += 1
                        self._emit_state()
                        return self.get_state_dict()
                return self.select_album(target_shelf, target_index, autoplay=True)

            if mode == "album_player":
                if action == "pause":
                    self.player.pause()
                    with self._lock:
                        self.state.playing = False
                        self.state.frame_ver += 1
                elif action == "next_track":
                    self.player.next_track()
                elif action == "prev_track":
                    self.player.prev_track()
                self._emit_state()
                return self.get_state_dict()

        return self.get_state_dict()

    def build_render_model(self, shelf_kind: str | None = None, index: int | None = None) -> RenderModel:
        with self._lock:
            if shelf_kind is not None and index is not None:
                items = self.shelves.get(shelf_kind, [])
                if items:
                    idx = index % len(items)
                    album = items[idx]
                    cover = self._fetch_cover_bytes(album)
                    return RenderModel(
                        shelf_label="私人唱片架" if shelf_kind == "crate" else "近期聆听",
                        mode_label="SHELF PREVIEW",
                        album_name=album.name,
                        track_title=album.name,
                        artist=album.artist,
                        playing=False,
                        album_index=idx,
                        album_count=len(items),
                        cover_bytes=cover,
                    )

            shelf_lbl = "私人唱片架" if self.state.shelf == "crate" else "近期聆听"
            mode_lbl = {
                "album_player": "ALBUM STREAM",
                "netease_mirror": "NETEASE SYNC",
            }.get(self.state.mode, "READY")
            return RenderModel(
                shelf_label=shelf_lbl,
                mode_label=mode_lbl,
                album_name=self.state.album_name or "PaperCrate",
                track_title=self.state.track_title or self.state.album_name or "Ready",
                artist=self.state.artist or "NetEase Cloud Music",
                playing=self.state.playing,
                album_index=self.state.album_index,
                album_count=max(1, self.state.album_count),
                track_index=self.state.track_index,
                track_count=self.state.track_count,
                cover_bytes=self._current_cover,
            )

    def render_frame_bytes(self, fmt: str, orient: str, shelf_kind: str | None = None, index: int | None = None) -> tuple[bytes, str, int]:
        model = self.build_render_model(shelf_kind=shelf_kind, index=index)
        payload = render_bsp_payload(model, orient=orient, fmt=fmt)
        return payload, self._hash_bytes(payload), self.state.frame_ver

    def render_preview_png(self, orient: str = "landscape", fmt: str = "gray4") -> bytes:
        import io
        model = self.build_render_model()
        img = render_card_image(model, orient=orient, fmt=fmt)
        buf = io.BytesIO()
        img.save(buf, format="PNG")
        return buf.getvalue()
