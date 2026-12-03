from __future__ import annotations

import base64
import json
import logging
import os
import shutil
import subprocess
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from .config import MEDIA_CONTROL_BIN, MIRROR_ENABLED

log = logging.getLogger("papercrate.mirror")


@dataclass
class MirrorSnapshot:
    active_netease: bool
    playing: bool
    title: str
    artist: str
    album: str
    artwork_bytes: bytes | None


@dataclass
class MirrorCapability:
    enabled: bool
    available: bool
    status: str  # "available" | "disabled" | "missing" | "unavailable" | "error"
    binary_path: str
    version: str
    reason: str

    def as_dict(self) -> dict[str, Any]:
        return {
            "enabled": self.enabled,
            "available": self.available,
            "status": self.status,
            "binary_path": self.binary_path,
            "version": self.version,
            "reason": self.reason,
        }


def resolve_media_control_binary(explicit_path: str = "") -> str | None:
    """Resolve media-control binary via explicit config or known macOS install locations."""
    explicit = explicit_path.strip()
    if explicit:
        p = Path(explicit)
        return str(p) if (p.is_file() and os.access(p, os.X_OK)) else None

    if MEDIA_CONTROL_BIN:
        p = Path(MEDIA_CONTROL_BIN)
        return str(p) if (p.is_file() and os.access(p, os.X_OK)) else None

    candidates = [
        "/opt/homebrew/bin/media-control",
        "/usr/local/bin/media-control",
        shutil.which("media-control") or "",
    ]
    for raw in candidates:
        if not raw:
            continue
        p = Path(raw)
        if p.is_file() and os.access(p, os.X_OK):
            return str(p)
    return None


class MediaMirror:
    """Reads Now Playing metadata and sends explicit commands via ungive/media-control."""

    TARGET_BUNDLE = "com.netease.163music"
    _COMMAND_MAP = {
        "play": "play",
        "pause": "pause",
        "next_track": "next-track",
        "prev_track": "previous-track",
    }

    def __init__(
        self,
        binary_path: str = "",
        enabled: bool | None = None,
        probe_ttl_s: float = 60.0,
    ) -> None:
        self._explicit_binary = binary_path
        self.enabled = MIRROR_ENABLED if enabled is None else bool(enabled)
        self._probe_ttl_s = probe_ttl_s
        self._last_probe_at = 0.0
        self._capability: MirrorCapability | None = None
        self._last_app_check_at = 0.0
        self._last_app_running = False

    def set_enabled(self, enabled: bool) -> MirrorCapability:
        self.enabled = bool(enabled)
        return self.probe_capability(force=True)

    def _run_tool(self, binary: str, args: list[str], timeout: float = 3.0) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [binary, *args],
            capture_output=True,
            text=True,
            timeout=timeout,
            check=False,
        )

    def probe_capability(self, force: bool = False) -> MirrorCapability:
        now = time.monotonic()
        if not force and self._capability is not None and (now - self._last_probe_at) < self._probe_ttl_s:
            return self._capability

        if not self.enabled:
            cap = MirrorCapability(
                enabled=False,
                available=False,
                status="disabled",
                binary_path=resolve_media_control_binary(self._explicit_binary) or "",
                version="",
                reason="Desktop mirror disabled in preferences",
            )
            self._capability = cap
            self._last_probe_at = now
            return cap

        binary = resolve_media_control_binary(self._explicit_binary)
        if not binary:
            cap = MirrorCapability(
                enabled=True,
                available=False,
                status="missing",
                binary_path="",
                version="",
                reason="media-control binary not found",
            )
            self._capability = cap
            self._last_probe_at = now
            return cap

        version = ""
        try:
            v_proc = self._run_tool(binary, ["version"], timeout=2.0)
            if v_proc.returncode == 0:
                version = v_proc.stdout.splitlines()[0].strip() if v_proc.stdout else ""
        except Exception:
            version = ""

        try:
            test_proc = self._run_tool(binary, ["test"], timeout=3.0)
            if test_proc.returncode == 0:
                cap = MirrorCapability(
                    enabled=True,
                    available=True,
                    status="available",
                    binary_path=binary,
                    version=version,
                    reason="",
                )
            else:
                # Fallback check: some setups allow `get` even if test client returns non-zero
                get_proc = self._run_tool(binary, ["get"], timeout=3.0)
                if get_proc.returncode == 0:
                    cap = MirrorCapability(
                        enabled=True,
                        available=True,
                        status="available",
                        binary_path=binary,
                        version=version,
                        reason="",
                    )
                else:
                    detail = (test_proc.stderr or test_proc.stdout or get_proc.stderr or "").strip()
                    cap = MirrorCapability(
                        enabled=True,
                        available=False,
                        status="unavailable",
                        binary_path=binary,
                        version=version,
                        reason=detail or f"media-control test exited with {test_proc.returncode}",
                    )
        except (OSError, subprocess.SubprocessError) as exc:
            cap = MirrorCapability(
                enabled=True,
                available=False,
                status="error",
                binary_path=binary,
                version=version,
                reason=str(exc),
            )

        self._capability = cap
        self._last_probe_at = now
        return cap

    def is_netease_app_running(self) -> bool:
        """Lightweight check to avoid spawning media-control when NeteaseMusic is not running."""
        now = time.monotonic()
        if (now - self._last_app_check_at) < 3.0:
            return self._last_app_running
        self._last_app_check_at = now
        try:
            proc = subprocess.run(
                ["/usr/bin/pgrep", "-x", "NeteaseMusic"],
                capture_output=True,
                text=True,
                timeout=1.0,
                check=False,
            )
            self._last_app_running = proc.returncode == 0
        except Exception:
            self._last_app_running = False
        return self._last_app_running

    def get_snapshot(self, require_running_app: bool = False) -> MirrorSnapshot | None:
        if not self.enabled:
            return None

        cap = self.probe_capability()
        if not cap.available or not cap.binary_path:
            return None

        if require_running_app and not self.is_netease_app_running():
            return MirrorSnapshot(
                active_netease=False,
                playing=False,
                title="",
                artist="",
                album="",
                artwork_bytes=None,
            )

        try:
            proc = self._run_tool(cap.binary_path, ["get"], timeout=3.0)
        except (OSError, subprocess.SubprocessError) as exc:
            log.debug("media-control get failed: %s", exc)
            return None

        if proc.returncode != 0:
            return None
        raw = proc.stdout.strip()
        if not raw or raw == "null":
            return None

        try:
            data = json.loads(raw)
        except json.JSONDecodeError:
            return None

        if data.get("bundleIdentifier") != self.TARGET_BUNDLE:
            return MirrorSnapshot(
                active_netease=False,
                playing=False,
                title="",
                artist="",
                album="",
                artwork_bytes=None,
            )

        art_b64 = data.get("artworkData")
        try:
            art_bytes = base64.b64decode(art_b64) if art_b64 else None
        except Exception:
            art_bytes = None
        return MirrorSnapshot(
            active_netease=True,
            playing=bool(data.get("playing")),
            title=str(data.get("title") or ""),
            artist=str(data.get("artist") or ""),
            album=str(data.get("album") or ""),
            artwork_bytes=art_bytes,
        )

    def send_command(self, action: str) -> bool:
        if not self.enabled:
            return False
        cmd = self._COMMAND_MAP.get(action)
        if not cmd:
            return False
        cap = self.probe_capability()
        if not cap.available or not cap.binary_path:
            return False

        # Never dispatch media keys if NeteaseMusic is not the active Now Playing app
        snap = self.get_snapshot(require_running_app=False)
        if snap is None or not snap.active_netease:
            log.info("Skipped mirror command %s because NeteaseMusic is not active Now Playing app", action)
            return False

        try:
            proc = self._run_tool(cap.binary_path, [cmd], timeout=3.0)
            return proc.returncode == 0
        except (OSError, subprocess.SubprocessError):
            return False
