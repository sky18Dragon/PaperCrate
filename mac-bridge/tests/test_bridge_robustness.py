import asyncio
import threading
import time

import httpx
import pytest
from fastapi.testclient import TestClient
from starlette.websockets import WebSocketDisconnect

import papercrate.app as app_module
import papercrate.controller as controller_module
from papercrate.album_player import AlbumPlayer, TrackItem
from papercrate.app import create_app
from papercrate.controller import AlbumEntry, NcmClient, PaperCrateController
from papercrate.credential_store import FileCredentialStore, SocketCredentialStore
from papercrate.media_mirror import MirrorSnapshot


class GatedNcm:
    """Serves albums at once unless a gate is set for that album id."""

    def __init__(self):
        self.gates: dict[str, threading.Event] = {}
        self.entered: dict[str, threading.Event] = {}

    def hold(self, album_id):
        self.gates[album_id] = threading.Event()
        self.entered[album_id] = threading.Event()

    def get_crate(self, cookie, limit=30):
        return [AlbumEntry(id=i, name=i, artist="", pic_url="", publish_time=1) for i in ("A", "B", "C")]

    def get_album(self, album_id, cookie=None):
        if album_id in self.gates:
            self.entered[album_id].set()
            assert self.gates[album_id].wait(5)
        return AlbumEntry(id=album_id, name=album_id, artist="", pic_url="", publish_time=1), [TrackItem("1", "t", "")]


class FakeMirror:
    def __init__(self):
        self.snapshot = MirrorSnapshot(False, False, "", "", "", None)

    def get_snapshot(self, require_running_app=False):
        return self.snapshot

    def send_command(self, action):
        return True


class FakePlayer:
    def __init__(self):
        self.tracks = []
        self.track_index = 0
        self.playing = False
        self.skips = 0

    def start_album(self, tracks, start_index=0):
        self.tracks, self.playing = list(tracks), True
        return True

    def pause(self):
        self.playing = False
        return True

    def resume(self):
        self.playing = True
        return True

    def next_track(self):
        self.skips += 1
        return True

    def stop(self):
        self.playing = False


@pytest.fixture
def ctrl(tmp_path):
    c = PaperCrateController(
        ncm=GatedNcm(), mirror=FakeMirror(), player=FakePlayer(),
        cookie_file=tmp_path / "cookie.json", cover_cache_dir=tmp_path / "covers",
    )
    c._cookie = "user"
    c.refresh_shelves()
    return c


def _select_in_background(ctrl, index, album_id):
    ctrl.ncm.hold(album_id)
    worker = threading.Thread(target=ctrl.select_album, args=("crate", index))
    worker.start()
    assert ctrl.ncm.entered[album_id].wait(5)
    return worker


def test_slow_selection_does_not_override_newer_one(ctrl):
    worker = _select_in_background(ctrl, 0, "A")
    ctrl.select_album("crate", 1)
    ctrl.ncm.gates["A"].set()
    worker.join(5)
    assert ctrl.state.album_id == "B" and ctrl.state.playing


@pytest.mark.parametrize("commands, playing", [(["pause"], False), (["pause", "play"], True)])
def test_pause_while_album_is_loading_is_honoured(ctrl, commands, playing):
    ctrl.select_album("crate", 0)
    worker = _select_in_background(ctrl, 1, "B")
    for action in commands:
        ctrl.handle_command({"action": action})
    ctrl.ncm.gates["B"].set()
    worker.join(5)
    assert ctrl.state.album_id == "B"
    assert ctrl.state.playing is playing and ctrl.player.playing is playing


@pytest.mark.parametrize("autoplay", [False, True])
def test_reselecting_loaded_album_keeps_its_track(ctrl, monkeypatch, autoplay):
    ctrl.select_album("crate", 0)
    ctrl.state.track_index = ctrl.player.track_index = 4
    ctrl.state.track_title = "fifth"
    ctrl.handle_command({"action": "pause"})
    monkeypatch.setattr(ctrl.player, "start_album", lambda *_a, **_k: pytest.fail("album restarted"))
    monkeypatch.setattr(ctrl.player, "stop", lambda: pytest.fail("progress discarded"))

    st = ctrl.handle_command({"action": "select_album", "album_index": 0, "autoplay": autoplay})
    assert (st["album_id"], st["track_index"], st["track_title"]) == ("A", 4, "fifth")
    assert st["playing"] is autoplay and ctrl.player.playing is autoplay


def test_reselecting_finished_album_starts_it_again(ctrl, monkeypatch):
    ctrl.select_album("crate", 0)
    ctrl.state.track_index, ctrl.state.playing = 4, False
    monkeypatch.setattr(ctrl.player, "resume", lambda: False)
    st = ctrl.handle_command({"action": "select_album", "album_index": 0, "autoplay": True})
    assert st["track_index"] == 0 and st["playing"] is True


def test_reselecting_loaded_album_cancels_selection_in_flight(ctrl):
    ctrl.select_album("crate", 0)
    ctrl.state.track_index = 4
    worker = _select_in_background(ctrl, 1, "B")
    ctrl.select_album("crate", 0, autoplay=False)
    ctrl.ncm.gates["B"].set()
    worker.join(5)
    assert ctrl.state.album_id == "A" and ctrl.state.track_index == 4 and not ctrl.state.playing


def test_logout_discards_selection_in_flight(ctrl):
    worker = _select_in_background(ctrl, 0, "A")
    ctrl.logout()
    ctrl.ncm.gates["A"].set()
    worker.join(5)
    assert ctrl.state.mode == "idle" and not ctrl.player.playing


def test_resent_command_runs_once(ctrl):
    client = TestClient(create_app(controller=ctrl, enable_background=False))
    ctrl.select_album("crate", 0)
    skip = {"action": "next_track", "cmd_id": "0000abcd"}
    assert client.post("/api/cmd", json=skip).status_code == 200
    assert client.post("/api/cmd", json=skip).json()["album_id"] == "A"
    assert ctrl.player.skips == 1
    client.post("/api/cmd", json={**skip, "cmd_id": "0000abce"})
    client.post("/api/cmd", json={"action": "next_track"})
    client.post("/api/cmd", json={"action": "next_track"})
    assert ctrl.player.skips == 4
    assert client.post("/api/cmd", json={**skip, "cmd_id": "bad id"}).status_code == 400


def test_failed_command_can_be_resent(ctrl, monkeypatch):
    ctrl.select_album("crate", 0)
    working = ctrl.player.next_track
    monkeypatch.setattr(ctrl.player, "next_track", lambda: 1 / 0)
    with pytest.raises(ZeroDivisionError):
        ctrl.handle_command({"action": "next_track", "cmd_id": "x1"})
    monkeypatch.setattr(ctrl.player, "next_track", working)
    ctrl.handle_command({"action": "next_track", "cmd_id": "x1"})
    assert ctrl.player.skips == 1


def test_battery_is_tracked_per_device(ctrl):
    def beat(host, pct):
        client = TestClient(app, client=(host, 1))
        return client.post("/api/cmd", json={"action": "heartbeat", "battery_pct": pct, "ext_pwr": False}).json()["frame_ver"]

    app = create_app(controller=ctrl, enable_background=False, device_token="")
    sticky, pico = beat("192.168.0.2", 80), beat("192.168.0.3", 30)
    assert beat("192.168.0.2", 80) == sticky
    assert beat("192.168.0.3", 29) != pico
    assert beat("192.168.0.2", 80) == sticky
    assert ctrl.build_render_model(device_id="192.168.0.2").battery_pct == 80
    assert ctrl.build_render_model(device_id="192.168.0.3").battery_pct == 29
    assert ctrl.build_render_model(device_id="192.168.0.4").battery_pct is None
    frame = TestClient(app, client=("192.168.0.2", 1)).get("/api/frame/current?fmt=mono")
    assert int(frame.headers["X-Frame-Ver"]) == sticky


@pytest.mark.parametrize("origin", ["https://evil.example", "null"])
def test_cross_origin_control_is_rejected(ctrl, origin):
    client = TestClient(create_app(controller=ctrl, enable_background=False))
    with pytest.raises(WebSocketDisconnect) as exc:
        with client.websocket_connect("/ws", headers={"origin": origin}):
            pass
    assert exc.value.code == 1008
    assert client.post("/api/cmd", json={"action": "pause"}, headers={"origin": origin}).status_code == 403


@pytest.mark.parametrize("headers", [{}, {"origin": "http://127.0.0.1:8787"}])
def test_devices_and_local_console_can_still_connect(ctrl, headers):
    client = TestClient(create_app(controller=ctrl, enable_background=False))
    with client.websocket_connect("/ws", headers=headers) as ws:
        assert ws.receive_json()["type"] == "state"


def test_ncm_requests_ignore_system_proxy(monkeypatch):
    seen = []
    real = httpx.Client
    monkeypatch.setattr(controller_module.httpx, "Client", lambda **kw: seen.append(kw) or real(**kw))
    ncm = NcmClient("http://127.0.0.1:9")
    for call in (ncm.qr_start, lambda: ncm.qr_check("k"), lambda: ncm.get_crate("c"),
                 lambda: ncm.get_album("1", "c"), lambda: ncm.get_song_url("1", "c")):
        with pytest.raises(httpx.HTTPError):
            call()
    ncm.wait_ready(0.01)
    assert len(seen) == 6 and all(kw["trust_env"] is False for kw in seen)


def test_poll_loop_survives_errors_and_keeps_mdns(ctrl, monkeypatch):
    polls, upkeep = [], []

    def failing_poll(require_running_app=False):
        polls.append(1)
        raise RuntimeError("media-control crashed")

    real_sleep = asyncio.sleep
    monkeypatch.setattr(app_module.asyncio, "sleep", lambda s: real_sleep(0.001))
    monkeypatch.setattr(app_module, "resolve_lan_ip", lambda **kw: "192.168.0.9")
    monkeypatch.setattr(app_module.MdnsManager, "register", lambda *a, **k: None)
    monkeypatch.setattr(app_module.MdnsManager, "unregister", lambda *a, **k: None)
    monkeypatch.setattr(app_module.MdnsManager, "ensure_registered", lambda self, ip: upkeep.append(ip))
    monkeypatch.setattr(ctrl.ncm, "wait_ready", lambda t: True, raising=False)
    monkeypatch.setattr(ctrl, "poll_mirror_once", failing_poll)
    with TestClient(create_app(controller=ctrl, enable_background=True)):
        deadline = time.monotonic() + 5
        while len(upkeep) < 2 and time.monotonic() < deadline:
            time.sleep(0.01)
    assert len(polls) >= 20 and upkeep[0] == "192.168.0.9"


def test_state_is_readable_while_leaving_mirror_fetches_cover(ctrl, monkeypatch):
    ctrl.mirror.snapshot = MirrorSnapshot(True, True, "T", "Ar", "Al", b"art")
    ctrl.poll_mirror_once()
    entered, release = threading.Event(), threading.Event()

    def slow_cover(album):
        entered.set()
        assert release.wait(5)
        return b"cover"

    monkeypatch.setattr(ctrl, "_fetch_cover_bytes", slow_cover)
    ctrl.mirror.snapshot = MirrorSnapshot(False, False, "", "", "", None)
    worker = threading.Thread(target=ctrl.poll_mirror_once)
    worker.start()
    assert entered.wait(5)
    reader = threading.Thread(target=ctrl.get_state_dict)
    reader.start()
    reader.join(1)
    blocked = reader.is_alive()
    release.set()
    worker.join(5)
    assert not blocked
    assert ctrl.state.mode == "idle" and ctrl.get_current_cover_bytes() == b"cover"


def test_pause_after_album_end_does_not_arm_last_track(tmp_path, monkeypatch):
    ended = threading.Event()

    class FinishedProc:
        def wait(self, timeout=None):
            return 0

    monkeypatch.setattr("papercrate.album_player.subprocess.Popen", lambda *a, **k: FinishedProc())
    player = AlbumPlayer(
        lambda _: None, lambda idx, playing: ended.set() if idx == 1 and not playing else None, audio_cache_dir=tmp_path
    )
    monkeypatch.setattr(player, "_download_audio", lambda track_id: tmp_path / track_id)
    player.start_album([TrackItem("1", "First", ""), TrackItem("2", "Last", "")])
    assert ended.wait(5)
    assert player.pause() is False
    assert player.resume() is False  # The controller then restarts the album from its first track.


class FlakySocketStore(SocketCredentialStore):
    online = True
    remote = ""

    def _request(self, op, value=None):
        if not self.online:
            raise TimeoutError
        if op == "get":
            return {"ok": True, "value": self.remote}
        self.remote = value or ""
        return {"ok": True}


def test_undelivered_credential_changes_win_until_synced(tmp_path):
    fallback = FileCredentialStore(tmp_path / "cookie.local.json")
    pending = FileCredentialStore(tmp_path / "cookie.pending.json")
    store = FlakySocketStore(tmp_path / "s", "t", fallback_store=fallback, pending_store=pending)
    store.remote = "old"

    store.online = False
    store.save("new")
    assert store.load() == "new" and store.remote == "old"
    store.online = True
    assert store.load() == "new" and store.remote == "new"
    assert not pending.path.exists()

    fallback.save("leftover")
    store.online = False
    store.delete()
    assert not fallback.path.exists() and store.load() == ""
    store.online = True
    assert store.load() == "" and store.remote == ""
    assert not pending.path.exists()

    # A damaged pending file must not be mistaken for a pending delete.
    store.save("kept")
    pending.path.write_text("{", encoding="utf-8")
    assert store.load() == "kept"
