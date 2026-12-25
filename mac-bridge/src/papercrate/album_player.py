from __future__ import annotations

import ipaddress
import os
import signal
import subprocess
import threading
from dataclasses import dataclass
from pathlib import Path
from typing import Callable
from urllib.parse import urlparse

import httpx

from .cache_manager import CacheManager, write_private_bytes
from .config import AUDIO_CACHE_DIR


def is_safe_remote_audio_url(url: str) -> bool:
    """Validate audio download URL is http(s) and does not target local/loopback hosts."""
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


@dataclass
class TrackItem:
    id: str
    name: str
    artist: str
    duration_ms: int = 0


class AlbumPlayer:
    """Sequential full-album audio player backed by macOS /usr/bin/afplay."""

    def __init__(
        self,
        resolve_url: Callable[[str], tuple[str, str] | None],
        on_track_change: Callable[[int, bool], None] | None = None,
        audio_cache_dir: Path | None = None,
        cache_manager: CacheManager | None = None,
    ) -> None:
        self._resolve_url = resolve_url
        self._on_track_change = on_track_change
        self._audio_cache_dir = audio_cache_dir or AUDIO_CACHE_DIR
        self._audio_cache_dir.mkdir(parents=True, exist_ok=True)
        self._cache_manager = cache_manager
        self._lock = threading.Lock()
        self._proc: subprocess.Popen | None = None
        self._paused = False
        self._stopping = False
        self._ended = False
        self._tracks: list[TrackItem] = []
        self._track_index = 0
        self._generation = 0

    @property
    def is_active(self) -> bool:
        with self._lock:
            return bool(self._tracks) and (self._proc is not None or self._paused)

    @property
    def is_playing(self) -> bool:
        with self._lock:
            return self._proc is not None and not self._paused

    @property
    def track_index(self) -> int:
        with self._lock:
            return self._track_index

    @property
    def tracks(self) -> list[TrackItem]:
        with self._lock:
            return list(self._tracks)

    def active_pid(self) -> int | None:
        with self._lock:
            if self._proc is not None and self._proc.poll() is None:
                return self._proc.pid
            return None

    def start_album(self, tracks: list[TrackItem], start_index: int = 0) -> bool:
        if not tracks:
            return False
        self.stop()
        with self._lock:
            self._tracks = list(tracks)
            self._track_index = max(0, min(start_index, len(tracks) - 1))
            self._paused = False
            self._stopping = False
            self._ended = False
            self._generation += 1
            gen = self._generation
        threading.Thread(target=self._play_current, args=(gen,), daemon=True).start()
        return True

    def _download_audio(self, track_id: str) -> Path | None:
        safe_id = "".join(ch for ch in str(track_id) if ch.isalnum() or ch in ("-", "_"))
        if not safe_id:
            return None
        for ext in ("mp3", "m4a", "flac", "aac", "wav"):
            cached = self._audio_cache_dir / f"{safe_id}.{ext}"
            if cached.exists() and cached.stat().st_size > 1024:
                try:
                    os.utime(cached, None)
                except OSError:
                    pass
                return cached

        resolved = self._resolve_url(track_id)
        if not resolved:
            return None
        url, audio_type = resolved
        if not is_safe_remote_audio_url(url):
            return None
        ext = (audio_type or "mp3").lower().lstrip(".")
        if ext not in ("mp3", "m4a", "flac", "aac", "wav"):
            ext = "mp3"
        dest = self._audio_cache_dir / f"{safe_id}.{ext}"
        with httpx.Client(timeout=20.0, follow_redirects=True) as client:
            resp = client.get(url)
            resp.raise_for_status()
            write_private_bytes(dest, resp.content)
        if self._cache_manager is not None:
            self._cache_manager.enforce_limit(protected_paths={dest})
        return dest

    def _play_current(self, gen: int) -> bool:
        with self._lock:
            if gen != self._generation or self._stopping or self._paused:
                return False
            if self._track_index >= len(self._tracks):
                self._tracks = []
                self._proc = None
                self._paused = False
                return False
            track = self._tracks[self._track_index]
            idx = self._track_index

        try:
            audio_path = self._download_audio(track.id)
        except Exception:
            audio_path = None

        if audio_path is None:
            # Skip unplayable/VIP-unavailable track inside album
            with self._lock:
                if gen != self._generation or self._stopping or self._paused:
                    return False
                if self._track_index + 1 < len(self._tracks):
                    self._track_index += 1
                    next_gen = self._generation
                    has_next = True
                else:
                    self._tracks = []
                    self._paused = False
                    has_next = False
            if has_next:
                return self._play_current(next_gen)
            if self._on_track_change:
                self._on_track_change(idx, False)
            return False

        with self._lock:
            if gen != self._generation or self._stopping or self._paused:
                return False

        try:
            proc = subprocess.Popen(
                ["/usr/bin/afplay", str(audio_path)],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
        except OSError:
            self._finish_track(gen, None, failed=True)
            return False
        with self._lock:
            if gen != self._generation or self._stopping or self._paused:
                proc.terminate()
                return False
            self._proc = proc
            self._paused = False

        if self._on_track_change:
            self._on_track_change(idx, True)

        watcher = threading.Thread(target=self._watch_process, args=(proc, gen), daemon=True)
        watcher.start()
        return True

    def _watch_process(self, proc: subprocess.Popen, gen: int) -> None:
        self._finish_track(gen, proc, failed=proc.wait() != 0)

    def _finish_track(self, gen: int, proc: subprocess.Popen | None, *, failed: bool) -> None:
        with self._lock:
            if gen != self._generation or self._stopping or self._proc is not proc:
                return
            self._proc = None
            idx = self._track_index
            advance = idx + 1 < len(self._tracks)
            if advance:
                self._track_index += 1
            else:
                self._paused = False
                self._ended = True
        if (failed or not advance) and self._on_track_change:
            self._on_track_change(idx, False)
        if advance:
            self._play_current(gen)

    def pause(self) -> bool:
        with self._lock:
            if self._proc and not self._paused:
                self._proc.send_signal(signal.SIGSTOP)
                self._paused = True
                return True
            if self._proc is None and self._tracks and not (self._stopping or self._paused or self._ended):
                self._paused = True
                self._generation += 1
                return True
            return self._paused

    def resume(self) -> bool:
        gen_to_start: int | None = None
        with self._lock:
            if self._proc and self._paused:
                self._proc.send_signal(signal.SIGCONT)
                self._paused = False
                return True
            if self._proc is None and self._paused and self._tracks and not self._stopping:
                self._paused = False
                self._generation += 1
                gen_to_start = self._generation
        if gen_to_start is not None:
            threading.Thread(target=self._play_current, args=(gen_to_start,), daemon=True).start()
            return True
        with self._lock:
            # Already playing, or the current track is still downloading: nothing to restart.
            return self._proc is not None or (bool(self._tracks) and not (self._stopping or self._ended))

    def next_track(self) -> bool:
        return self._restart_at(lambda i, n: (i + 1) % n)

    def prev_track(self) -> bool:
        return self._restart_at(lambda i, n: (i - 1) % n)

    def play_track(self, index: int) -> bool:
        """Jump straight to track `index` (0-based) of the loaded album, e.g. an Up Next tap."""
        return self._restart_at(lambda _i, n: index if 0 <= index < n else None)

    def _restart_at(self, pick: Callable[[int, int], int | None]) -> bool:
        with self._lock:
            if not self._tracks:
                return False
            target = pick(self._track_index, len(self._tracks))
            if target is None:
                return False
            self._track_index = target
            self._paused = False
            self._ended = False
            self._generation += 1
            gen = self._generation
            self._terminate_proc_locked()
        threading.Thread(target=self._play_current, args=(gen,), daemon=True).start()
        return True

    def _terminate_proc_locked(self) -> None:
        if self._proc is not None:
            proc = self._proc
            self._proc = None
            self._paused = False
            try:
                proc.send_signal(signal.SIGCONT)
            except OSError:
                pass
            try:
                proc.terminate()
                proc.wait(timeout=1.0)
            except Exception:
                try:
                    proc.kill()
                except OSError:
                    pass

    def stop(self) -> None:
        with self._lock:
            self._stopping = True
            self._generation += 1
            self._terminate_proc_locked()
            self._tracks = []
            self._track_index = 0
            self._paused = False
