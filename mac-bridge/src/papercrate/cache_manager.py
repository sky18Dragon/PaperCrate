from __future__ import annotations

import os
import tempfile
from pathlib import Path
from typing import Any


def write_private_bytes(path: Path, data: bytes) -> None:
    """Atomically write bytes with 0600 permissions."""
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=".pc.", suffix=".tmp", dir=str(path.parent))
    tmp_path = Path(tmp_name)
    try:
        os.chmod(fd, 0o600)
        with os.fdopen(fd, "wb") as fp:
            fp.write(data)
        os.replace(tmp_path, path)
        os.chmod(path, 0o600)
    except Exception:
        try:
            tmp_path.unlink(missing_ok=True)
        except OSError:
            pass
        raise


class CacheManager:
    """Manages cover & audio caches with size caps and explicit cleanup."""

    def __init__(self, cover_dir: Path, audio_dir: Path, max_mb: int = 512) -> None:
        self.cover_dir = cover_dir
        self.audio_dir = audio_dir
        self.max_mb = max(32, int(max_mb))
        self.cover_dir.mkdir(parents=True, exist_ok=True)
        self.audio_dir.mkdir(parents=True, exist_ok=True)

    @property
    def max_bytes(self) -> int:
        return self.max_mb * 1024 * 1024

    def set_max_mb(self, max_mb: int) -> None:
        self.max_mb = max(32, int(max_mb))

    def _collect_files(self, directory: Path) -> list[tuple[Path, int, float]]:
        entries: list[tuple[Path, int, float]] = []
        if not directory.exists():
            return entries
        for item in directory.iterdir():
            if not item.is_file() or item.name.startswith("."):
                continue
            try:
                st = item.stat()
                entries.append((item, st.st_size, st.st_mtime))
            except OSError:
                continue
        return entries

    def enforce_limit(self, protected_paths: set[Path] | None = None) -> int:
        """Evict oldest cached files (by mtime) when total size exceeds max_bytes."""
        protected = {p.resolve() for p in (protected_paths or set()) if p is not None}
        all_files = self._collect_files(self.cover_dir) + self._collect_files(self.audio_dir)
        total = sum(size for _, size, _ in all_files)
        limit = self.max_bytes
        if total <= limit:
            return 0

        removed = 0
        all_files.sort(key=lambda row: row[2])
        for path, size, _ in all_files:
            if total <= limit:
                break
            try:
                if path.resolve() in protected:
                    continue
                path.unlink(missing_ok=True)
                total -= size
                removed += 1
            except OSError:
                continue
        return removed

    def get_stats(self) -> dict[str, Any]:
        covers = self._collect_files(self.cover_dir)
        audios = self._collect_files(self.audio_dir)
        cover_bytes = sum(s for _, s, _ in covers)
        audio_bytes = sum(s for _, s, _ in audios)
        return {
            "total_bytes": cover_bytes + audio_bytes,
            "cover_bytes": cover_bytes,
            "audio_bytes": audio_bytes,
            "cover_files": len(covers),
            "audio_files": len(audios),
            "limit_mb": self.max_mb,
            "limit_bytes": self.max_bytes,
        }

    def clear_all(self, protected_paths: set[Path] | None = None) -> int:
        protected = {p.resolve() for p in (protected_paths or set()) if p is not None}
        removed = 0
        for path, _, _ in self._collect_files(self.cover_dir) + self._collect_files(self.audio_dir):
            try:
                if path.resolve() in protected:
                    continue
                path.unlink(missing_ok=True)
                removed += 1
            except OSError:
                continue
        return removed
