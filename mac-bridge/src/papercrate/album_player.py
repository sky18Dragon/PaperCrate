from __future__ import annotations

import signal
import subprocess
import threading
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

import httpx

from .config import AUDIO_CACHE_DIR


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
    ) -> None:
        self._resolve_url = resolve_url
        self._on_track_change = on_track_change
        self._lock = threading.Lock()
        self._proc: subprocess.Popen | None = None
        self._paused = False
        self._stopping = False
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

    def start_album(self, tracks: list[TrackItem], start_index: int = 0) -> bool:
        if not tracks:
            return False
        self.stop()
        with self._lock:
            self._tracks = list(tracks)
            self._track_index = max(0, min(start_index, len(tracks) - 1))
            self._paused = False
            self._stopping = False
            self._generation += 1
            gen = self._generation
        threading.Thread(target=self._play_current, args=(gen,), daemon=True).start()
        return True

    def _download_audio(self, track_id: str) -> Path | None:
        for ext in ("mp3", "m4a", "flac", "aac", "wav"):
            cached = AUDIO_CACHE_DIR / f"{track_id}.{ext}"
            if cached.exists() and cached.stat().st_size > 1024:
                return cached

        resolved = self._resolve_url(track_id)
        if not resolved:
            return None
        url, audio_type = resolved
        ext = (audio_type or "mp3").lower().lstrip(".")
        dest = AUDIO_CACHE_DIR / f"{track_id}.{ext}"
        with httpx.Client(timeout=20.0, follow_redirects=True) as client:
            resp = client.get(url)
            resp.raise_for_status()
            dest.write_bytes(resp.content)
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

        proc = subprocess.Popen(
            ["/usr/bin/afplay", str(audio_path)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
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
        rc = proc.wait()
        with self._lock:
            if gen != self._generation or self._stopping or self._proc is not proc:
                return
            self._proc = None
            if rc != 0:
                return
            if self._track_index + 1 < len(self._tracks):
                self._track_index += 1
                advance = True
            else:
                advance = False
                self._paused = False
        if advance:
            self._play_current(gen)
        elif self._on_track_change:
            self._on_track_change(self._track_index, False)

    def pause(self) -> bool:
        with self._lock:
            if self._proc and not self._paused:
                self._proc.send_signal(signal.SIGSTOP)
                self._paused = True
                return True
            if self._proc is None and self._tracks and not self._stopping and not self._paused:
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
        return self._proc is not None

    def next_track(self) -> bool:
        with self._lock:
            if not self._tracks:
                return False
            self._track_index = (self._track_index + 1) % len(self._tracks)
            self._paused = False
            self._generation += 1
            gen = self._generation
            self._terminate_proc_locked()
        threading.Thread(target=self._play_current, args=(gen,), daemon=True).start()
        return True

    def prev_track(self) -> bool:
        with self._lock:
            if not self._tracks:
                return False
            self._track_index = (self._track_index - 1) % len(self._tracks)
            self._paused = False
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
