import time

from papercrate.cache_manager import CacheManager, write_private_bytes
from papercrate.network_utils import is_usable_lan_ip, resolve_lan_ip


def test_cache_manager_evicts_oldest_files_over_limit(tmp_path):
    cover_dir = tmp_path / "covers"
    audio_dir = tmp_path / "audio"
    mgr = CacheManager(cover_dir=cover_dir, audio_dir=audio_dir, max_mb=32)

    old_file = audio_dir / "old.mp3"
    new_file = audio_dir / "new.mp3"
    write_private_bytes(old_file, b"A" * 1024)
    time.sleep(0.02)
    write_private_bytes(new_file, b"B" * 1024)

    assert (old_file.stat().st_mode & 0o777) == 0o600
    stats = mgr.get_stats()
    assert stats["audio_files"] == 2
    assert stats["total_bytes"] == 2048

    removed = mgr.clear_all(protected_paths={new_file})
    assert removed == 1
    assert not old_file.exists()
    assert new_file.exists()


def test_usable_lan_ip_filtering_and_manual_override():
    assert is_usable_lan_ip("192.168.1.25") is True
    assert is_usable_lan_ip("10.0.0.12") is True
    assert is_usable_lan_ip("127.0.0.1") is False
    assert is_usable_lan_ip("169.254.10.1") is False
    assert is_usable_lan_ip("198.18.0.1") is False

    assert resolve_lan_ip(preferred_iface="auto", advertise_ip="192.168.31.88") == "192.168.31.88"
