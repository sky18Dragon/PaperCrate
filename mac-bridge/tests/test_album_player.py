import threading
import time
from pathlib import Path

from papercrate.album_player import AlbumPlayer, TrackItem


def test_start_album_is_non_blocking_and_handles_all_fail():
    started = threading.Event()
    release = threading.Event()
    events: list[tuple[int, bool]] = []

    def slow_fail_resolve(tid: str):
        started.set()
        release.wait(timeout=2.0)
        return None

    player = AlbumPlayer(
        resolve_url=slow_fail_resolve,
        on_track_change=lambda idx, playing: events.append((idx, playing)),
    )

    t0 = time.monotonic()
    ok = player.start_album([TrackItem(id="999001", name="Test", artist="Artist")])
    elapsed = time.monotonic() - t0
    assert ok is True
    assert elapsed < 0.2
    assert started.wait(timeout=1.0)
    release.set()

    deadline = time.monotonic() + 2.0
    while not events and time.monotonic() < deadline:
        time.sleep(0.02)
    assert events == [(0, False)]


def test_pause_during_download_prevents_afplay_and_resume_replays(tmp_path, monkeypatch):
    download_started = threading.Event()
    download_release = threading.Event()
    spawned: list[list[str]] = []

    dummy_mp3 = tmp_path / "track1.mp3"
    dummy_mp3.write_bytes(b"ID3" + b"\x00" * 2048)

    class FakeProc:
        def send_signal(self, sig):
            pass

        def terminate(self):
            pass

        def wait(self, timeout=None):
            return 0

    def fake_popen(cmd, **kwargs):
        spawned.append(list(cmd))
        return FakeProc()

    monkeypatch.setattr("papercrate.album_player.subprocess.Popen", fake_popen)

    player = AlbumPlayer(resolve_url=lambda tid: None)

    def fake_download(tid: str) -> Path:
        download_started.set()
        download_release.wait(timeout=2.0)
        return dummy_mp3

    monkeypatch.setattr(player, "_download_audio", fake_download)

    assert player.start_album([TrackItem(id="123", name="Song", artist="Singer")]) is True
    assert download_started.wait(timeout=1.0)
    assert player.pause() is True
    download_release.set()
    time.sleep(0.08)
    assert spawned == []

    assert player.resume() is True
    deadline = time.monotonic() + 2.0
    while not spawned and time.monotonic() < deadline:
        time.sleep(0.02)
    assert len(spawned) == 1
    assert spawned[0][0] == "/usr/bin/afplay"
    player.stop()


def test_failed_afplay_notifies_and_advances(tmp_path, monkeypatch):
    finished = threading.Event()
    events = []
    returncodes = iter((1, 0))

    class FakeProc:
        def wait(self):
            return next(returncodes)

    def on_track_change(index, playing):
        events.append((index, playing))
        if index == 1 and not playing:
            finished.set()

    monkeypatch.setattr("papercrate.album_player.subprocess.Popen", lambda *args, **kwargs: FakeProc())
    player = AlbumPlayer(lambda _: None, on_track_change, audio_cache_dir=tmp_path)
    monkeypatch.setattr(player, "_download_audio", lambda track_id: tmp_path / f"{track_id}.mp3")
    assert player.start_album([TrackItem("1", "First", ""), TrackItem("2", "Second", "")])
    assert finished.wait(timeout=2)
    assert events == [(0, True), (0, False), (1, True), (1, False)]


def test_play_track_rejects_out_of_range_without_restarting():
    player = AlbumPlayer(resolve_url=lambda tid: None)
    assert player.play_track(0) is False  # no album loaded
    with player._lock:
        player._tracks = [TrackItem(id="1", name="A", artist="X"), TrackItem(id="2", name="B", artist="X")]
        gen = player._generation
    assert player.play_track(5) is False
    assert player.play_track(-1) is False
    assert player._generation == gen and player.track_index == 0


def test_resume_while_track_is_downloading_does_not_ask_for_restart(monkeypatch):
    entered, release = threading.Event(), threading.Event()
    player = AlbumPlayer(resolve_url=lambda tid: None)

    def slow_download(tid: str) -> None:
        entered.set()
        release.wait(timeout=2.0)

    monkeypatch.setattr(player, "_download_audio", slow_download)
    tracks = [TrackItem(id=str(i), name="t", artist="") for i in range(3)]
    assert player.start_album(tracks, start_index=2)
    assert entered.wait(timeout=1.0)
    assert player.resume() is True
    assert player.track_index == 2
    player.stop()
    release.set()
    assert player.resume() is False
