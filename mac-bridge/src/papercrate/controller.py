from __future__ import annotations

import hashlib
import io
import ipaddress
import json
import logging
import os
import secrets
import threading
import time
from collections import OrderedDict
from concurrent.futures import ThreadPoolExecutor
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any, Callable
from urllib.parse import urlparse

import httpx
from PIL import Image

from .album_player import AlbumPlayer, TrackItem
from .cache_manager import CacheManager, write_private_bytes
from .config import (
    ADMIN_TOKEN,
    APP_MODE,
    AUDIO_CACHE_DIR,
    CACHE_MAX_MB,
    COOKIE_FILE,
    COVER_CACHE_DIR,
    CRED_SOCKET_PATH,
    DEFAULT_FALLBACK_ALBUM_IDS,
    MAC_BRIDGE_DIR,
    NCM_API_URL,
    PATHS,
    load_persisted_language,
    normalize_language,
    parse_language,
    save_persisted_language,
)
from .credential_store import (
    CredentialStore,
    FileCredentialStore,
    SocketCredentialStore,
    migrate_legacy_cookie_if_needed,
)
from .epd_renderer import (
    DEFAULT_PROFILE,
    DISPLAY_PROFILES,
    NOW_PLAYING_ROWS,
    RenderModel,
    get_display_profile,
    render_bsp_payload,
    render_card_image,
    validate_profile_format,
)
from .media_mirror import MediaMirror

log = logging.getLogger("papercrate.controller")

_RECENT_COMMANDS_MAX = 64


def _is_safe_cover_url(url: str) -> bool:
    try:
        parsed = urlparse(url)
    except Exception:
        return False
    if parsed.scheme not in ("http", "https"):
        return False
    host = (parsed.hostname or "").strip().lower()
    if not host or host in ("localhost", "localhost.localdomain"):
        return False
    try:
        ip = ipaddress.ip_address(host)
        if ip.is_loopback or ip.is_link_local or ip.is_private or ip.is_multicast:
            return False
    except ValueError:
        pass
    return True


def _neighbor_album_indices(idx: int, count: int) -> tuple[list[int], list[int]]:
    """Return nearest-first (prev_indices, next_indices) for Cover Flow without duplicating slots."""
    if count <= 1 or idx < 0:
        return [], []
    idx %= count
    if count == 2:
        return ([], [1]) if idx == 0 else ([0], [])
    if count in (3, 4):
        return [(idx - 1) % count], [(idx + 1) % count]
    return [(idx - 1) % count, (idx - 2) % count], [(idx + 1) % count, (idx + 2) % count]


def _wants_coverflow_neighbors(orient: str) -> bool:
    """Every profile renders its Cover Flow record shelf (with neighbour sleeves) in landscape."""
    return orient == "landscape"


@dataclass
class AlbumEntry:
    id: str
    name: str
    artist: str
    pic_url: str
    track_count: int = 0
    publish_time: int = 0


@dataclass
class PlaybackState:
    type: str = "state"
    mode: str = "idle"          # "album_player" | "netease_mirror" | "idle"
    playing: bool = False
    shelf: str = "crate"
    album_index: int = 0
    album_count: int = 0
    album_id: str = ""
    album_name: str = ""
    track_title: str = ""
    artist: str = ""
    track_index: int = 0
    track_count: int = 0
    publish_time: int = 0
    cover_hash: str = ""
    frame_ver: int = 1
    shelf_ver: int = field(default_factory=lambda: secrets.randbelow(1 << 30) + 1)


@dataclass
class _DeviceTelemetry:
    posture: str | None = None
    battery_pct: int | None = None
    ext_pwr: bool | None = None
    frame_rev: int = 0  # Advances when a value drawn on this device's frame changes.


@dataclass(eq=False)
class _PendingSelection:
    """Album selection still loading; play/pause received meanwhile updates autoplay."""

    autoplay: bool


class StaleShelfError(ValueError):
    pass


class NcmClient:
    """HTTP client talking to local Node @neteasecloudmusicapienhanced/api wrapper."""

    def __init__(self, base_url: str = NCM_API_URL) -> None:
        self.base_url = base_url.rstrip("/")

    @staticmethod
    def _client(timeout_s: float) -> httpx.Client:
        # The API is local and requests carry the account cookie: never route them through a system proxy.
        return httpx.Client(timeout=timeout_s, trust_env=False)

    def wait_ready(self, timeout_s: float = 6.0) -> bool:
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            try:
                with self._client(1.0) as c:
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
        with self._client(10.0) as c:
            r = c.get(f"{self.base_url}/qr/start")
            r.raise_for_status()
            return r.json()

    def qr_check(self, key: str) -> dict[str, Any]:
        with self._client(10.0) as c:
            r = c.get(f"{self.base_url}/qr/check", params={"key": key})
            r.raise_for_status()
            return r.json()

    def get_crate(self, cookie: str, limit: int = 30) -> list[AlbumEntry]:
        with self._client(12.0) as c:
            r = c.get(f"{self.base_url}/crate", params={"limit": limit}, headers=self._headers(cookie))
            r.raise_for_status()
            return [
                AlbumEntry(
                    id=a["id"],
                    name=a["name"],
                    artist=a["artist"],
                    pic_url=a.get("picUrl", ""),
                    track_count=int(a.get("trackCount", 0)),
                    publish_time=int(a.get("publishTime", 0)),
                )
                for a in r.json().get("albums", [])
            ]

    def get_album(self, album_id: str, cookie: str | None = None) -> tuple[AlbumEntry, list[TrackItem]]:
        with self._client(12.0) as c:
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
                publish_time=int(a.get("publishTime", 0)),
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
        with self._client(12.0) as c:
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
        cookie_file: Path | None = None,
        credential_store: CredentialStore | None = None,
        cache_manager: CacheManager | None = None,
        cover_cache_dir: Path | None = None,
        language: str | None = None,
        settings_file: Path | None = None,
    ) -> None:
        self.ncm = ncm or NcmClient()
        self.mirror = mirror or MediaMirror()
        self.cover_cache_dir = cover_cache_dir or COVER_CACHE_DIR
        self.cover_cache_dir.mkdir(parents=True, exist_ok=True)
        self.cache_manager = cache_manager or CacheManager(
            cover_dir=self.cover_cache_dir,
            audio_dir=AUDIO_CACHE_DIR,
            max_mb=CACHE_MAX_MB,
        )

        self.cookie_file = cookie_file or COOKIE_FILE
        if credential_store is not None:
            self._credential_store: CredentialStore = credential_store
        elif cookie_file is None and APP_MODE and CRED_SOCKET_PATH:
            self._credential_store = SocketCredentialStore(
                socket_path=Path(CRED_SOCKET_PATH),
                admin_token=ADMIN_TOKEN,
                fallback_store=FileCredentialStore(self.cookie_file),
                pending_store=FileCredentialStore(self.cookie_file.with_name("cookie.pending.json")),
            )
            migrate_legacy_cookie_if_needed(
                target_store=self._credential_store,
                legacy_paths=[
                    MAC_BRIDGE_DIR / ".local" / "cookie.local.json",
                    self.cookie_file,
                ],
                marker_path=PATHS.migration_marker,
            )
        else:
            self._credential_store = FileCredentialStore(self.cookie_file)

        self._cookie = self._load_cookie()
        if settings_file is not None:
            self._settings_file = settings_file
        elif cookie_file is not None:
            self._settings_file = self.cookie_file.parent / "settings.json"
        else:
            self._settings_file = PATHS.settings_file

        env_lang = os.environ.get("PAPERCRATE_LANGUAGE", "").strip()
        if language is not None and str(language).strip():
            self._language = parse_language(language)
        elif env_lang:
            self._language = normalize_language(env_lang)
        else:
            self._language = load_persisted_language(self._settings_file) or "zh"

        self._lock = threading.RLock()
        self._listeners: list[Callable[[dict[str, Any]], None]] = []

        self.shelves: dict[str, list[AlbumEntry]] = {"crate": []}
        self._shelf_cookie: str | None = None
        self._shelf_refresh_needed = True
        self.state = PlaybackState()
        self._current_cover: bytes | None = None
        self._loaded_album_id: str = ""
        self._device_telemetry: dict[str, _DeviceTelemetry] = {}
        self._last_telemetry = _DeviceTelemetry()
        self._selection: _PendingSelection | None = None
        self._recent_commands: OrderedDict[str, None] = OrderedDict()
        self._ws_clients_count: int = 0
        self._last_device_seen_wall: float | None = None
        self._last_device_seen_mono: float | None = None
        self._last_device_ip: str = ""
        self._last_device_transport: str = ""
        self._seen_device_ips: set[str] = set()
        self._mirror_poll_misses = 0

        self.player = player or AlbumPlayer(
            resolve_url=lambda tid: self.ncm.get_song_url(tid, self._cookie),
            on_track_change=self._on_player_track_change,
            audio_cache_dir=self.cache_manager.audio_dir,
            cache_manager=self.cache_manager,
        )

    def _load_cookie(self) -> str:
        try:
            return str(self._credential_store.load() or "")
        except Exception:
            return ""

    def save_cookie(self, cookie: str) -> None:
        with self._lock:
            self._cookie = cookie
        self._credential_store.save(cookie)

    def logout(self) -> dict[str, Any]:
        with self._lock:
            self._cookie = ""
            self._selection = None
            if self.state.mode == "album_player":
                self.player.stop()
                self.state.mode = "idle"
                self.state.playing = False
                self._loaded_album_id = ""
                self.state.album_id = ""
                self.state.frame_ver += 1
        self._credential_store.delete()
        counts = self.refresh_shelves()
        return {"ok": True, "auth": False, "counts": counts}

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

    def get_state_dict(self, device_id: str | None = None) -> dict[str, Any]:
        with self._lock:
            state = asdict(self.state)
            state["frame_ver"] = self._frame_ver_locked(device_id)
            return state

    def _frame_ver_locked(self, device_id: str | None) -> int:
        """Shared revision plus the device's own telemetry revision (all devices for local viewers)."""
        if device_id is None:
            return self.state.frame_ver + sum(t.frame_rev for t in self._device_telemetry.values())
        telemetry = self._device_telemetry.get(device_id)
        return self.state.frame_ver + (telemetry.frame_rev if telemetry else 0)

    def _telemetry_locked(self, device_id: str | None) -> _DeviceTelemetry:
        if device_id is None:
            return self._last_telemetry
        return self._device_telemetry.get(device_id) or _DeviceTelemetry()

    def _update_telemetry(self, cmd: dict[str, Any], device_id: str | None) -> None:
        if not any(key in cmd for key in ("posture", "battery_pct", "ext_pwr")):
            return
        with self._lock:
            telemetry = self._device_telemetry.setdefault(device_id or "", _DeviceTelemetry())
            self._last_telemetry = telemetry
            before = (telemetry.battery_pct, bool(telemetry.ext_pwr))
            for key in ("posture", "battery_pct", "ext_pwr"):
                if key in cmd:
                    setattr(telemetry, key, cmd[key])
            if "battery_pct" not in cmd and "ext_pwr" in cmd and "posture" in cmd:
                telemetry.battery_pct = None  # Older Pico firmware omits invalid PMU readings.
            changed = before != (telemetry.battery_pct, bool(telemetry.ext_pwr))
            if changed:
                telemetry.frame_rev += 1
        if changed:
            self._emit_state()

    def get_language(self) -> str:
        with self._lock:
            return self._language

    def set_language(self, language: str) -> str:
        normalized = parse_language(language)
        changed = False
        with self._lock:
            changed = (normalized != self._language)
            self._language = normalized
            save_persisted_language(self._settings_file, normalized)
            if changed:
                self.state.frame_ver += 1
        if changed:
            self._emit_state()
        return normalized

    def get_current_cover_bytes(self) -> bytes | None:
        with self._lock:
            return self._current_cover

    def get_current_cover_png(self, size: int = 160) -> bytes | None:
        raw = self.get_current_cover_bytes()
        if not raw:
            return None
        try:
            img = Image.open(io.BytesIO(raw)).convert("RGB")
            img.thumbnail((size, size), Image.Resampling.LANCZOS)
            buf = io.BytesIO()
            img.save(buf, format="PNG")
            return buf.getvalue()
        except Exception:
            return None

    def set_ws_client_count(self, count: int) -> None:
        with self._lock:
            self._ws_clients_count = max(0, int(count))

    def record_device_activity(self, client_ip: str | None, transport: str) -> None:
        ip = (client_ip or "").strip()
        if not ip or ip in ("127.0.0.1", "::1", "testclient"):
            return
        with self._lock:
            self._last_device_seen_wall = time.time()
            self._last_device_seen_mono = time.monotonic()
            self._last_device_ip = ip
            self._last_device_transport = transport
            self._seen_device_ips.add(ip)

    def get_device_status(self, stale_after_s: float = 45.0) -> dict[str, Any]:
        with self._lock:
            now_mono = time.monotonic()
            recently_seen = (
                self._last_device_seen_mono is not None
                and (now_mono - self._last_device_seen_mono) <= stale_after_s
            )
            connected = self._ws_clients_count > 0 or recently_seen
            return {
                "connected": connected,
                "ws_clients": self._ws_clients_count,
                "active_connections": max(self._ws_clients_count, 1 if recently_seen else 0),
                "last_seen_epoch": self._last_device_seen_wall,
                "last_client_ip": self._last_device_ip or None,
                "transport": self._last_device_transport or None,
                "posture": self._last_telemetry.posture,
                "battery_pct": self._last_telemetry.battery_pct,
                "ext_pwr": self._last_telemetry.ext_pwr,
            }

    def get_mirror_status(self) -> dict[str, Any]:
        probe = getattr(self.mirror, "probe_capability", None)
        if callable(probe):
            cap = probe()
            if hasattr(cap, "as_dict"):
                return cap.as_dict()
        return {
            "enabled": True,
            "available": True,
            "status": "available",
            "binary_path": "",
            "version": "",
            "reason": "",
        }

    def set_mirror_enabled(self, enabled: bool) -> dict[str, Any]:
        setter = getattr(self.mirror, "set_enabled", None)
        if callable(setter):
            cap = setter(enabled)
            if not enabled and self._leave_mirror():
                self._emit_state()
            return cap.as_dict() if hasattr(cap, "as_dict") else self.get_mirror_status()
        return self.get_mirror_status()

    def _hash_bytes(self, data: bytes | None) -> str:
        if not data:
            return ""
        return hashlib.sha1(data).hexdigest()[:12]

    def _fetch_cover_bytes(self, album: AlbumEntry) -> bytes | None:
        if not album.id:
            return None
        safe_id = "".join(ch for ch in str(album.id) if ch.isalnum() or ch in ("-", "_"))
        if not safe_id:
            return None
        cache_path = self.cover_cache_dir / f"album_{safe_id}.jpg"
        if cache_path.exists() and cache_path.stat().st_size > 256:
            try:
                os.utime(cache_path, None)
            except OSError:
                pass
            return cache_path.read_bytes()
        if not album.pic_url or not _is_safe_cover_url(album.pic_url):
            return None
        try:
            url = f"{album.pic_url}?param=500y500" if "?" not in album.pic_url else album.pic_url
            with httpx.Client(timeout=10.0, follow_redirects=True) as c:
                r = c.get(url)
                r.raise_for_status()
                write_private_bytes(cache_path, r.content)
                self.cache_manager.enforce_limit(protected_paths={cache_path})
                return r.content
        except Exception:
            return None

    def _fetch_covers_for_albums(self, albums: list[AlbumEntry]) -> tuple[bytes | None, ...]:
        if not albums:
            return ()
        if len(albums) == 1:
            try:
                return (self._fetch_cover_bytes(albums[0]),)
            except Exception:
                return (None,)
        results: list[bytes | None] = [None] * len(albums)
        with ThreadPoolExecutor(max_workers=min(4, len(albums))) as pool:
            futures = [(i, pool.submit(self._fetch_cover_bytes, album)) for i, album in enumerate(albums)]
            for i, fut in futures:
                try:
                    results[i] = fut.result()
                except Exception:
                    results[i] = None
        return tuple(results)

    @property
    def shelf_refresh_needed(self) -> bool:
        """True until a refresh completes without upstream failures."""
        with self._lock:
            return self._shelf_refresh_needed

    def _keep_shelf_locked(self, cookie: str) -> bool:
        """Decide whether a failed refresh must leave the current shelf untouched."""
        self._shelf_refresh_needed = True
        return bool(self.shelves["crate"]) and self._shelf_cookie == cookie

    def refresh_shelves(self) -> dict[str, int]:
        with self._lock:
            cookie = self._cookie
        crate: list[AlbumEntry] = []
        failed = False
        if cookie:
            try:
                crate = self.ncm.get_crate(cookie)
            except Exception as exc:
                log.warning("Shelf refresh failed: %s", type(exc).__name__)
                failed = True
                with self._lock:
                    if self._cookie != cookie or self._keep_shelf_locked(cookie):
                        return {"crate": len(self.shelves["crate"])}

        if not crate:
            for aid in DEFAULT_FALLBACK_ALBUM_IDS:
                try:
                    album, _ = self.ncm.get_album(aid, cookie)
                    crate.append(album)
                except Exception:
                    failed = True

        if crate and crate[0].publish_time == 0:
            try:
                full_first, tracks = self.ncm.get_album(crate[0].id, cookie)
                crate[0].publish_time = full_first.publish_time
                if full_first.track_count or tracks:
                    crate[0].track_count = full_first.track_count or len(tracks)
            except Exception:
                pass

        # Warm the idle cover outside the lock so a slow CDN cannot stall state readers.
        with self._lock:
            idle_album_id = self.state.album_id
        idle_album = next((a for a in crate if a.id == idle_album_id), crate[0] if crate else None)
        covers = {idle_album.id: self._fetch_cover_bytes(idle_album)} if idle_album else {}

        with self._lock:
            # Discard results of a session that logged in or out while this refresh was in flight.
            if self._cookie != cookie or (failed and self._keep_shelf_locked(cookie)):
                return {"crate": len(self.shelves["crate"])}
            changed = self.shelves["crate"] != crate
            self.shelves["crate"] = crate
            self._shelf_cookie = cookie
            self._shelf_refresh_needed = failed
            self.state.shelf = "crate"
            self.state.album_count = len(crate)
            self.state.album_index = self._find_album_index_locked(self.state.album_id)
            if changed:
                self.state.shelf_ver = self.state.shelf_ver % 2_147_483_647 + 1
                self.state.frame_ver += 1
            if self.state.mode == "idle" and changed:
                self._restore_idle_album_locked(covers)
        self._emit_state()
        return {"crate": len(crate)}

    def get_shelf(self, kind: str = "crate") -> list[dict[str, Any]]:
        with self._lock:
            items = self.shelves.get("crate", [])
            return [
                {
                    "index": i,
                    "id": a.id,
                    "name": a.name,
                    "artist": a.artist,
                    "track_count": a.track_count,
                    "publish_time": a.publish_time,
                    "cover_hash": self._hash_bytes(a.pic_url.encode("utf-8")) if a.pic_url else "",
                }
                for i, a in enumerate(items)
            ]

    def get_shelf_snapshot(self, kind: str) -> dict[str, Any]:
        with self._lock:
            return {"kind": kind, "shelf_ver": self.state.shelf_ver, "albums": self.get_shelf(kind)}

    def _sync_player_track_locked(self) -> None:
        tracks = self.player.tracks
        idx = self.player.track_index
        self.state.track_index = idx
        self.state.track_count = len(tracks)
        self.state.playing = True
        if 0 <= idx < len(tracks):
            self.state.track_title = tracks[idx].name
            self.state.artist = tracks[idx].artist
        self.state.frame_ver += 1

    def _up_next_titles_locked(self) -> tuple[str, ...]:
        if self.state.mode != "album_player" or not self._loaded_album_id or self._loaded_album_id != self.state.album_id:
            return ()
        start = self.state.track_index + 1
        return tuple(t.name for t in self.player.tracks[start : start + NOW_PLAYING_ROWS])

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

    def _find_album_index_locked(self, album_id: str) -> int:
        return next((i for i, entry in enumerate(self.shelves["crate"]) if entry.id == album_id), -1)

    def _idle_album_index_locked(self) -> int:
        idx = self._find_album_index_locked(self.state.album_id)
        return 0 if idx < 0 and self.shelves["crate"] else idx

    def _leave_mirror(self) -> bool:
        """Return from mirroring to the shelf, fetching the cover without holding the lock."""
        covers: dict[str, bytes | None] = {}
        while True:
            with self._lock:
                if self.state.mode != "netease_mirror":
                    return False
                idx = self._idle_album_index_locked()
                album = self.shelves["crate"][idx] if idx >= 0 else None
                if album is None or album.id in covers:
                    self._restore_idle_album_locked(covers)
                    return True
            covers[album.id] = self._fetch_cover_bytes(album)

    def _restore_idle_album_locked(self, covers: dict[str, bytes | None]) -> None:
        idx = self._idle_album_index_locked()
        album = self.shelves["crate"][idx] if idx >= 0 else None
        self.state.mode = "idle"
        self.state.playing = False
        self.state.album_index = idx
        self.state.album_id = album.id if album else ""
        self.state.album_name = album.name if album else ""
        self.state.track_title = self.state.album_name
        self.state.artist = album.artist if album else ""
        self.state.track_index = 0
        self.state.track_count = album.track_count if album else 0
        self.state.publish_time = album.publish_time if album else 0
        self._loaded_album_id = ""
        self._current_cover = covers.get(album.id) if album else None
        self.state.cover_hash = self._hash_bytes(self._current_cover)
        self.state.frame_ver += 1

    def _is_loaded_album_locked(self, album_id: str) -> bool:
        return (
            self.state.mode == "album_player"
            and bool(album_id)
            and album_id == self.state.album_id == self._loaded_album_id
        )

    def _keep_loaded_album_locked(self, play: bool) -> bool:
        """Play or pause the loaded album at its current track; False when it has to be started again."""
        if not self.player.tracks:
            return False
        if play:
            if not self.player.resume():
                return False
        else:
            self.player.pause()
        self.state.playing = play
        self.state.frame_ver += 1
        return True

    def select_album(
        self, shelf: str, index: int, autoplay: bool = True, shelf_ver: int | None = None
    ) -> dict[str, Any]:
        with self._lock:
            items = self.shelves.get("crate", [])
            if not items or (shelf_ver is not None and shelf_ver != self.state.shelf_ver):
                return self.get_state_dict()
            idx = index % len(items)
            album = items[idx]
            # Browsing away and back re-selects the current album: keep its track and position.
            kept = self._is_loaded_album_locked(album.id) and self._keep_loaded_album_locked(autoplay)
            selection = self._selection = None if kept else _PendingSelection(autoplay)
        if kept:
            self._emit_state()
            return self.get_state_dict()

        try:
            full_album, tracks = self.ncm.get_album(album.id, self._cookie)
        except Exception:
            full_album, tracks = album, []

        pub_time = full_album.publish_time or album.publish_time
        cover = self._fetch_cover_bytes(full_album)
        snap = self.mirror.get_snapshot() if autoplay else None
        with self._lock:
            if self._selection is not selection:
                return self.get_state_dict()  # A newer selection or a logout superseded this one.
            self._selection = None
            autoplay = selection.autoplay
            idx = self._find_album_index_locked(album.id)
            if idx < 0 or (shelf_ver is not None and shelf_ver != self.state.shelf_ver):
                return self.get_state_dict()
            if snap and snap.active_netease and snap.playing:
                self.mirror.send_command("pause")
            if autoplay and tracks:
                started = self.player.start_album(tracks, start_index=0)
            else:
                self.player.stop()
                started = False
            if pub_time:
                self.shelves["crate"][idx].publish_time = pub_time
            if tracks:
                self.shelves["crate"][idx].track_count = len(tracks)
            self.state.mode = "album_player"
            self.state.shelf = "crate"
            self.state.album_index = idx
            self.state.album_count = len(self.shelves["crate"])
            self.state.album_id = full_album.id
            self.state.album_name = full_album.name
            self.state.track_index = 0
            self.state.track_count = len(tracks)
            self.state.publish_time = pub_time
            self.state.track_title = tracks[0].name if tracks else full_album.name
            self.state.artist = tracks[0].artist if tracks else full_album.artist
            self.state.playing = started
            self._loaded_album_id = full_album.id if started else ""
            self._current_cover = cover
            self.state.cover_hash = self._hash_bytes(cover)
            self.state.frame_ver += 1

        self._emit_state()
        return self.get_state_dict()

    def poll_mirror_once(self, require_running_app: bool = False) -> None:
        if require_running_app:
            try:
                snap = self.mirror.get_snapshot(require_running_app=True)
            except TypeError:
                snap = self.mirror.get_snapshot()
        else:
            snap = self.mirror.get_snapshot()

        source_gone = False
        with self._lock:
            mirroring = self.state.mode == "netease_mirror"
            if snap is None:
                if not require_running_app or not mirroring:
                    return
                self._mirror_poll_misses += 1
                if self._mirror_poll_misses < 3:
                    return
            else:
                self._mirror_poll_misses = 0
            if snap is None or not snap.active_netease:
                if not mirroring:
                    return
                source_gone = True
            elif mirroring or snap.playing:
                track_changed = not mirroring or (
                    self.state.track_title, self.state.artist, self.state.album_name
                ) != (snap.title, snap.artist, snap.album)
                cover = snap.artwork_bytes
                if not cover and not track_changed:
                    cover = self._current_cover
                cover_hash = self._hash_bytes(cover)
                if not track_changed and self.state.playing == snap.playing and self.state.cover_hash == cover_hash:
                    return
                if self.state.mode == "album_player":
                    self.player.stop()
                self.state.mode = "netease_mirror"
                self.state.playing = snap.playing
                self.state.track_title = snap.title
                self.state.artist = snap.artist
                self.state.album_name = snap.album
                self.state.track_count = 0
                self.state.track_index = 0
                self.state.publish_time = 0
                self._current_cover = cover
                self.state.cover_hash = cover_hash
                self.state.frame_ver += 1
            else:
                return
        if source_gone and not self._leave_mirror():
            return
        self._emit_state()

    def handle_command(self, cmd: dict[str, Any], device_id: str | None = None) -> dict[str, Any]:
        cmd_id = str(cmd.get("cmd_id") or "")
        if cmd_id:
            with self._lock:
                if cmd_id in self._recent_commands:
                    return self.get_state_dict(device_id)  # Client retry of a command already accepted.
                self._recent_commands[cmd_id] = None
                if len(self._recent_commands) > _RECENT_COMMANDS_MAX:
                    self._recent_commands.popitem(last=False)
        try:
            self._update_telemetry(cmd, device_id)
            self._run_action(cmd)
        except Exception:
            with self._lock:
                self._recent_commands.pop(cmd_id, None)
            raise
        return self.get_state_dict(device_id)

    def _run_action(self, cmd: dict[str, Any]) -> dict[str, Any]:
        action = str(cmd.get("action") or "")
        shelf_ver = cmd.get("shelf_ver")
        if action in ("heartbeat", "switch_shelf"):
            return self.get_state_dict()

        if action == "select_album":
            index = int(cmd.get("album_index", 0))
            # Current Sticky / Read Pico firmware sends an explicit autoplay flag; older
            # firmware falls back to the legacy "landscape plays, portrait cues" posture rule.
            autoplay = cmd["autoplay"] if "autoplay" in cmd else cmd.get("posture") != "portrait"
            return self.select_album("crate", index, autoplay=autoplay, shelf_ver=shelf_ver)

        if action in ("play", "pause", "next_track", "prev_track"):
            if action in ("play", "pause"):
                with self._lock:
                    if self._selection is not None:
                        self._selection.autoplay = action == "play"
            mode = self.state.mode
            if mode == "netease_mirror":
                ok = self.mirror.send_command(action)
                if ok and action in ("play", "pause"):
                    with self._lock:
                        self.state.playing = (action == "play")
                        self.state.frame_ver += 1
                    self._emit_state()
                elif ok:
                    self.poll_mirror_once()
                return self.get_state_dict()

            if action == "play":
                raw_index = cmd.get("album_index")
                target_index = int(raw_index) if raw_index is not None else self.state.album_index
                if shelf_ver is not None and shelf_ver != self.state.shelf_ver:
                    return self.get_state_dict()
                with self._lock:
                    resumed = (
                        target_index == self.state.album_index
                        and self._is_loaded_album_locked(self.state.album_id)
                        and self._keep_loaded_album_locked(True)
                    )
                if resumed:
                    self._emit_state()
                    return self.get_state_dict()
                if target_index == -1 and self.state.album_index == -1:
                    target_index = 0
                return self.select_album("crate", target_index, autoplay=True, shelf_ver=shelf_ver)

            if mode == "album_player":
                if action == "pause":
                    self.player.pause()
                    with self._lock:
                        self.state.playing = False
                        self.state.frame_ver += 1
                elif action == "next_track":
                    if self.player.next_track():
                        with self._lock:
                            self._sync_player_track_locked()
                elif action == "prev_track":
                    if self.player.prev_track():
                        with self._lock:
                            self._sync_player_track_locked()
                self._emit_state()
                return self.get_state_dict()

            if action in ("next_track", "prev_track") and self.shelves.get("crate"):
                return self.select_album("crate", max(0, self.state.album_index), autoplay=True)

        if action == "play_track":
            # Portrait "Up Next" tap: only honoured for the album the device is looking at.
            try:
                track_index = int(cmd["track_index"])
                album_index = int(cmd.get("album_index", self.state.album_index))
            except (KeyError, TypeError, ValueError):
                return self.get_state_dict()
            with self._lock:
                current = (
                    album_index == self.state.album_index
                    and (shelf_ver is None or shelf_ver == self.state.shelf_ver)
                    and self._is_loaded_album_locked(self.state.album_id)
                )
            if current and self.player.play_track(track_index):
                with self._lock:
                    self._sync_player_track_locked()
                self._emit_state()
            return self.get_state_dict()

        return self.get_state_dict()

    def build_render_model(
        self,
        shelf_kind: str | None = None,
        index: int | None = None,
        include_neighbors: bool = True,
        device_id: str | None = None,
    ) -> RenderModel:
        center_album: AlbumEntry | None = None
        prev_albums: list[AlbumEntry] = []
        next_albums: list[AlbumEntry] = []

        with self._lock:
            lang = self._language
            telemetry = self._telemetry_locked(device_id)
            batt_pct = telemetry.battery_pct
            ext_pwr = bool(telemetry.ext_pwr)
            shelf_label = "私人唱片架" if lang == "zh" else "Personal Crate"
            items = list(self.shelves.get("crate", []))

            if shelf_kind is not None and index is not None and items:
                idx = index % len(items)
                center_album = items[idx]
                if include_neighbors:
                    p_idx, n_idx = _neighbor_album_indices(idx, len(items))
                    prev_albums = [items[i] for i in p_idx]
                    next_albums = [items[i] for i in n_idx]
                base_model = RenderModel(
                    shelf_label=shelf_label,
                    mode_label="唱片架预览" if lang == "zh" else "SHELF PREVIEW",
                    album_name=center_album.name,
                    track_title=center_album.name,
                    artist=center_album.artist,
                    playing=False,
                    album_index=idx,
                    album_count=len(items),
                    track_count=center_album.track_count,
                    publish_time=center_album.publish_time,
                    battery_pct=batt_pct,
                    ext_power=ext_pwr,
                    cover_bytes=None,
                    language=lang,
                )
            else:
                if (
                    include_neighbors
                    and self.state.mode != "netease_mirror"
                    and items
                    and 0 <= self.state.album_index < len(items)
                ):
                    p_idx, n_idx = _neighbor_album_indices(self.state.album_index, len(items))
                    prev_albums = [items[i] for i in p_idx]
                    next_albums = [items[i] for i in n_idx]
                base_model = RenderModel(
                    shelf_label=shelf_label,
                    mode_label="",
                    album_name=self.state.album_name or ("私人唱片架" if lang == "zh" else "PaperCrate"),
                    track_title=self.state.track_title or self.state.album_name or ("就绪" if lang == "zh" else "Ready"),
                    artist=self.state.artist or ("网易云音乐" if lang == "zh" else "NetEase Cloud Music"),
                    playing=self.state.playing,
                    album_index=self.state.album_index,
                    album_count=max(1, self.state.album_count),
                    track_index=self.state.track_index,
                    track_count=self.state.track_count,
                    publish_time=self.state.publish_time,
                    battery_pct=batt_pct,
                    ext_power=ext_pwr,
                    cover_bytes=self._current_cover,
                    up_next=self._up_next_titles_locked(),
                    language=lang,
                )

        if center_album is not None:
            fetched = self._fetch_covers_for_albums([center_album, *prev_albums, *next_albums])
            base_model.cover_bytes = fetched[0]
            n_prev = len(prev_albums)
            base_model.prev_covers = fetched[1 : 1 + n_prev]
            base_model.next_covers = fetched[1 + n_prev :]
        elif prev_albums or next_albums:
            fetched = self._fetch_covers_for_albums([*prev_albums, *next_albums])
            n_prev = len(prev_albums)
            base_model.prev_covers = fetched[:n_prev]
            base_model.next_covers = fetched[n_prev:]

        return base_model

    def get_capabilities(self) -> dict[str, Any]:
        return {
            "protocol_version": 2,
            "default_profile": DEFAULT_PROFILE,
            "profiles": {
                pid: prof.to_capability_dict()
                for pid, prof in DISPLAY_PROFILES.items()
            },
        }

    def render_frame_bytes(
        self,
        fmt: str,
        orient: str,
        shelf_kind: str | None = None,
        index: int | None = None,
        profile: str = DEFAULT_PROFILE,
        shelf_ver: int | None = None,
        device_id: str | None = None,
    ) -> tuple[bytes, str, int]:
        prof = validate_profile_format(profile, fmt)
        with self._lock:
            if shelf_ver is not None and shelf_ver != self.state.shelf_ver:
                raise StaleShelfError()
            frame_ver = self._frame_ver_locked(device_id)
        model = self.build_render_model(
            shelf_kind=shelf_kind,
            index=index,
            include_neighbors=_wants_coverflow_neighbors(orient),
            device_id=device_id,
        )
        payload = render_bsp_payload(model, orient=orient, fmt=fmt, profile=prof.profile_id)
        return payload, self._hash_bytes(payload), frame_ver

    def render_preview_png(
        self,
        orient: str = "landscape",
        fmt: str | None = None,
        profile: str = DEFAULT_PROFILE,
    ) -> bytes:
        prof = get_display_profile(profile)
        effective_fmt = fmt or prof.default_fmt
        validate_profile_format(profile, effective_fmt)
        model = self.build_render_model(
            include_neighbors=_wants_coverflow_neighbors(orient),
        )
        img = render_card_image(model, orient=orient, fmt=effective_fmt, profile=prof.profile_id)
        buf = io.BytesIO()
        img.save(buf, format="PNG")
        return buf.getvalue()
