from pathlib import Path

from papercrate.config import resolve_paths
from papercrate.credential_store import (
    FileCredentialStore,
    migrate_legacy_cookie_if_needed,
)
from papercrate.logging_utils import sanitize_log_text


def test_resolve_paths_dev_vs_app_mode(tmp_path):
    fake_home = tmp_path / "home"
    fake_repo_bridge = tmp_path / "repo" / "mac-bridge"

    dev = resolve_paths(env={}, home=fake_home, mac_bridge_dir=fake_repo_bridge)
    assert dev.app_mode is False
    assert dev.data_dir == fake_repo_bridge / ".local"
    assert dev.cache_dir == fake_repo_bridge / ".cache"

    app = resolve_paths(env={"PAPERCRATE_APP_MODE": "1"}, home=fake_home, mac_bridge_dir=fake_repo_bridge)
    assert app.app_mode is True
    assert app.data_dir == fake_home / "Library" / "Application Support" / "PaperCrate"
    assert app.cache_dir == fake_home / "Library" / "Caches" / "PaperCrate"
    assert app.log_dir == fake_home / "Library" / "Logs" / "PaperCrate"


def test_file_credential_store_atomic_and_permissions(tmp_path):
    cookie_path = tmp_path / "cookie.local.json"
    store = FileCredentialStore(cookie_path)
    store.save("MUSIC_U=secret123; __csrf=abc")
    assert store.load() == "MUSIC_U=secret123; __csrf=abc"
    assert (cookie_path.stat().st_mode & 0o777) == 0o600
    store.delete()
    assert store.load() == ""


def test_non_destructive_legacy_cookie_migration(tmp_path):
    legacy = tmp_path / "legacy.json"
    legacy.write_text('{"cookie": "MUSIC_U=legacy_val"}', encoding="utf-8")
    target_path = tmp_path / "target.json"
    target = FileCredentialStore(target_path)
    marker = tmp_path / ".migrated_v1"

    assert migrate_legacy_cookie_if_needed(target, [legacy], marker) is True
    assert target.load() == "MUSIC_U=legacy_val"
    assert legacy.exists()  # Never deleted

    # Second call does not overwrite target even if target changes
    target.save("MUSIC_U=new_val")
    assert migrate_legacy_cookie_if_needed(target, [legacy], marker) is False
    assert target.load() == "MUSIC_U=new_val"


def test_log_sanitization():
    raw = 'Header X-NCM-Cookie: MUSIC_U=abcdef123456; __csrf=xyz789; X-PaperCrate-Admin-Token=tok_999'
    cleaned = sanitize_log_text(raw)
    assert "abcdef123456" not in cleaned
    assert "xyz789" not in cleaned
    assert "tok_999" not in cleaned
    assert "[REDACTED]" in cleaned
