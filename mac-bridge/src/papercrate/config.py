import os
from pathlib import Path

BRIDGE_HOST = os.environ.get("PAPERCRATE_HOST", "0.0.0.0")
BRIDGE_PORT = int(os.environ.get("PAPERCRATE_PORT", "8787"))
NCM_API_URL = os.environ.get("PAPERCRATE_NCM_API_URL", "http://127.0.0.1:8788")

MAC_BRIDGE_DIR = Path(__file__).resolve().parents[2]
LOCAL_DIR = MAC_BRIDGE_DIR / ".local"
COOKIE_FILE = LOCAL_DIR / "cookie.local.json"
CACHE_DIR = MAC_BRIDGE_DIR / ".cache"
COVER_CACHE_DIR = CACHE_DIR / "covers"
AUDIO_CACHE_DIR = CACHE_DIR / "audio"

# Public fallback albums so Sticky works immediately before QR login
DEFAULT_FALLBACK_ALBUM_IDS = ["18918", "18907", "18886"]

for _d in (LOCAL_DIR, COVER_CACHE_DIR, AUDIO_CACHE_DIR):
    _d.mkdir(parents=True, exist_ok=True)
