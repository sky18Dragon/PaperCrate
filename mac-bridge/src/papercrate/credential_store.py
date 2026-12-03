from __future__ import annotations

import json
import os
import socket
import tempfile
from pathlib import Path
from typing import Protocol


class CredentialStore(Protocol):
    def load(self) -> str: ...
    def save(self, cookie: str) -> None: ...
    def delete(self) -> None: ...


class FileCredentialStore:
    """Atomic 0600 JSON credential store for CLI/dev mode and tests."""

    def __init__(self, path: Path) -> None:
        self.path = path

    def load(self) -> str:
        if not self.path.exists():
            return ""
        try:
            data = json.loads(self.path.read_text("utf-8"))
            return str(data.get("cookie", ""))
        except Exception:
            return ""

    def save(self, cookie: str) -> None:
        self.path.parent.mkdir(parents=True, exist_ok=True)
        payload = json.dumps({"cookie": cookie}, ensure_ascii=False)
        fd, tmp_name = tempfile.mkstemp(prefix=".cookie.", suffix=".tmp", dir=str(self.path.parent))
        tmp_path = Path(tmp_name)
        try:
            os.chmod(fd, 0o600)
            with os.fdopen(fd, "w", encoding="utf-8") as fp:
                fp.write(payload)
            os.replace(tmp_path, self.path)
            os.chmod(self.path, 0o600)
        except Exception:
            try:
                tmp_path.unlink(missing_ok=True)
            except OSError:
                pass
            raise

    def delete(self) -> None:
        try:
            self.path.unlink(missing_ok=True)
        except OSError:
            pass


class SocketCredentialStore:
    """Unix-domain socket credential client backed by Swift KeychainStore in App Mode."""

    def __init__(
        self,
        socket_path: Path,
        admin_token: str,
        fallback_store: CredentialStore | None = None,
        timeout_s: float = 2.5,
    ) -> None:
        self.socket_path = socket_path
        self.admin_token = admin_token
        self.fallback_store = fallback_store
        self.timeout_s = timeout_s

    def _request(self, op: str, value: str | None = None) -> dict:
        if not self.socket_path.exists():
            raise FileNotFoundError(f"Credential socket not found: {self.socket_path}")
        req: dict[str, str] = {"token": self.admin_token, "op": op}
        if value is not None:
            req["value"] = value
        encoded = (json.dumps(req, ensure_ascii=False) + "\n").encode("utf-8")

        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
            sock.settimeout(self.timeout_s)
            sock.connect(str(self.socket_path))
            sock.sendall(encoded)
            chunks: list[bytes] = []
            while True:
                buf = sock.recv(4096)
                if not buf:
                    break
                chunks.append(buf)
                if b"\n" in buf:
                    break
        raw = b"".join(chunks).decode("utf-8", errors="replace").strip()
        if not raw:
            raise RuntimeError("Empty response from credential socket")
        resp = json.loads(raw)
        if not resp.get("ok"):
            raise RuntimeError(str(resp.get("error") or "Credential socket error"))
        return resp

    def load(self) -> str:
        try:
            resp = self._request("get")
            return str(resp.get("value") or "")
        except Exception:
            if self.fallback_store is not None:
                return self.fallback_store.load()
            return ""

    def save(self, cookie: str) -> None:
        try:
            self._request("set", cookie)
        except Exception:
            if self.fallback_store is not None:
                self.fallback_store.save(cookie)
            else:
                raise

    def delete(self) -> None:
        try:
            self._request("delete")
        except Exception:
            if self.fallback_store is not None:
                self.fallback_store.delete()
            else:
                raise


def migrate_legacy_cookie_if_needed(
    target_store: CredentialStore,
    legacy_paths: list[Path],
    marker_path: Path,
) -> bool:
    """One-time non-destructive migration from legacy cookie.local.json files.

    Never overwrites existing credentials in target_store and never deletes legacy files.
    """
    if marker_path.exists():
        return False

    existing = ""
    try:
        existing = target_store.load()
    except Exception:
        existing = ""

    if existing:
        marker_path.parent.mkdir(parents=True, exist_ok=True)
        marker_path.write_text("existing\n", encoding="utf-8")
        return False

    migrated = False
    for legacy_path in legacy_paths:
        if not legacy_path.exists():
            continue
        val = FileCredentialStore(legacy_path).load().strip()
        if val:
            target_store.save(val)
            migrated = True
            break

    if migrated:
        marker_path.parent.mkdir(parents=True, exist_ok=True)
        marker_path.write_text("migrated\n", encoding="utf-8")
    return migrated
