from __future__ import annotations

import base64
import json
import subprocess
from dataclasses import dataclass


@dataclass
class MirrorSnapshot:
    active_netease: bool
    playing: bool
    title: str
    artist: str
    album: str
    artwork_bytes: bytes | None


class MediaMirror:
    """Reads Now Playing metadata and sends explicit commands via ungive/media-control."""

    TARGET_BUNDLE = "com.netease.163music"

    def get_snapshot(self) -> MirrorSnapshot | None:
        try:
            proc = subprocess.run(
                ["media-control", "get"],
                capture_output=True,
                text=True,
                timeout=3.0,
                check=False,
            )
        except (OSError, subprocess.SubprocessError):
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
        art_bytes = base64.b64decode(art_b64) if art_b64 else None
        return MirrorSnapshot(
            active_netease=True,
            playing=bool(data.get("playing")),
            title=str(data.get("title") or ""),
            artist=str(data.get("artist") or ""),
            album=str(data.get("album") or ""),
            artwork_bytes=art_bytes,
        )

    def send_command(self, action: str) -> bool:
        mapping = {
            "play": "play",
            "pause": "pause",
            "next_track": "next",
            "prev_track": "previous",
        }
        cmd = mapping.get(action)
        if not cmd:
            return False
        try:
            proc = subprocess.run(
                ["media-control", cmd],
                capture_output=True,
                text=True,
                timeout=3.0,
                check=False,
            )
            return proc.returncode == 0
        except (OSError, subprocess.SubprocessError):
            return False
