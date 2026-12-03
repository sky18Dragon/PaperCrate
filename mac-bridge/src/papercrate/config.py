from __future__ import annotations

import os
from dataclasses import dataclass
from pathlib import Path
from typing import Mapping


@dataclass(frozen=True)
class RuntimePaths:
    app_mode: bool
    mac_bridge_dir: Path
    data_dir: Path
    cache_dir: Path
    cover_cache_dir: Path
    audio_cache_dir: Path
    log_dir: Path
    cookie_file: Path
    assets_dir: Path
    fonts_dir: Path | None
    migration_marker: Path


def _env_flag(env: Mapping[str, str], key: str, default: bool = False) -> bool:
    raw = env.get(key)
    if raw is None:
        return default
    return raw.strip().lower() in ("1", "true", "yes", "on")


def _env_int(env: Mapping[str, str], key: str, default: int) -> int:
    raw = env.get(key)
    if raw is None or not raw.strip():
        return default
    try:
        return int(raw.strip())
    except ValueError:
        return default


def resolve_paths(
    env: Mapping[str, str] | None = None,
    home: Path | None = None,
    mac_bridge_dir: Path | None = None,
) -> RuntimePaths:
    """Resolve runtime directories for either App Mode (~/Library/...) or Dev Mode (.local/.cache)."""
    e = os.environ if env is None else env
    home_dir = home or Path.home()
    bridge_root = mac_bridge_dir or Path(__file__).resolve().parents[2]
    app_mode = _env_flag(e, "PAPERCRATE_APP_MODE", default=False)

    if app_mode:
        default_data = home_dir / "Library" / "Application Support" / "PaperCrate"
        default_cache = home_dir / "Library" / "Caches" / "PaperCrate"
        default_log = home_dir / "Library" / "Logs" / "PaperCrate"
    else:
        default_data = bridge_root / ".local"
        default_cache = bridge_root / ".cache"
        default_log = bridge_root / ".local" / "logs"

    data_dir = Path(e.get("PAPERCRATE_DATA_DIR") or default_data).expanduser()
    cache_dir = Path(e.get("PAPERCRATE_CACHE_DIR") or default_cache).expanduser()
    log_dir = Path(e.get("PAPERCRATE_LOG_DIR") or default_log).expanduser()
    cover_cache_dir = cache_dir / "covers"
    audio_cache_dir = cache_dir / "audio"
    cookie_file = Path(e.get("PAPERCRATE_COOKIE_FILE") or (data_dir / "cookie.local.json")).expanduser()

    repo_assets = bridge_root.parent / "docs" / "assets"
    assets_dir = Path(e.get("PAPERCRATE_ASSETS_DIR") or repo_assets).expanduser()
    fonts_env = e.get("PAPERCRATE_FONTS_DIR", "").strip()
    fonts_dir = Path(fonts_env).expanduser() if fonts_env else None
    migration_marker = data_dir / ".migrated_v1"

    return RuntimePaths(
        app_mode=app_mode,
        mac_bridge_dir=bridge_root,
        data_dir=data_dir,
        cache_dir=cache_dir,
        cover_cache_dir=cover_cache_dir,
        audio_cache_dir=audio_cache_dir,
        log_dir=log_dir,
        cookie_file=cookie_file,
        assets_dir=assets_dir,
        fonts_dir=fonts_dir,
        migration_marker=migration_marker,
    )


def ensure_runtime_dirs(paths: RuntimePaths) -> None:
    for d in (
        paths.data_dir,
        paths.cache_dir,
        paths.cover_cache_dir,
        paths.audio_cache_dir,
        paths.log_dir,
    ):
        d.mkdir(parents=True, exist_ok=True)


PATHS = resolve_paths()
ensure_runtime_dirs(PATHS)

APP_MODE = PATHS.app_mode
BRIDGE_HOST = os.environ.get("PAPERCRATE_HOST", "0.0.0.0")
BRIDGE_PORT = _env_int(os.environ, "PAPERCRATE_PORT", 8787)
NCM_API_URL = os.environ.get("PAPERCRATE_NCM_API_URL", "http://127.0.0.1:8788")

MAC_BRIDGE_DIR = PATHS.mac_bridge_dir
LOCAL_DIR = PATHS.data_dir
DATA_DIR = PATHS.data_dir
COOKIE_FILE = PATHS.cookie_file
CACHE_DIR = PATHS.cache_dir
COVER_CACHE_DIR = PATHS.cover_cache_dir
AUDIO_CACHE_DIR = PATHS.audio_cache_dir
LOG_DIR = PATHS.log_dir
ASSETS_DIR = PATHS.assets_dir
FONTS_DIR = PATHS.fonts_dir

MEDIA_CONTROL_BIN = os.environ.get("PAPERCRATE_MEDIA_CONTROL_BIN", "").strip()
ADMIN_TOKEN = os.environ.get("PAPERCRATE_ADMIN_TOKEN", "").strip()
CRED_SOCKET_PATH = os.environ.get("PAPERCRATE_CRED_SOCKET", "").strip()
DEVICE_TOKEN = os.environ.get("PAPERCRATE_DEVICE_TOKEN", "").strip()
PREFERRED_IFACE = os.environ.get("PAPERCRATE_PREFERRED_IFACE", "auto").strip() or "auto"
ADVERTISE_IP = os.environ.get("PAPERCRATE_ADVERTISE_IP", "").strip()
MIRROR_ENABLED = _env_flag(os.environ, "PAPERCRATE_MIRROR_ENABLED", default=True)
CACHE_MAX_MB = max(32, _env_int(os.environ, "PAPERCRATE_CACHE_MAX_MB", 512))
LOG_LEVEL = (os.environ.get("PAPERCRATE_LOG_LEVEL", "INFO").strip() or "INFO").upper()

# Public fallback albums so Sticky works immediately before QR login
DEFAULT_FALLBACK_ALBUM_IDS = ["18918", "18907", "18886"]
