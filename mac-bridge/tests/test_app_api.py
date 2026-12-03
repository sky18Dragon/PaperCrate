from pathlib import Path
from fastapi.testclient import TestClient

from papercrate.album_player import TrackItem
from papercrate.app import create_app
from papercrate.controller import AlbumEntry, PaperCrateController
from papercrate.epd_renderer import GRAY4_BYTES, MONO_BYTES
from papercrate.media_mirror import MirrorSnapshot


class FakeNcm:
    def get_crate(self, cookie, limit=30):
        return [
            AlbumEntry(id="18918", name="Jay", artist="周杰伦", pic_url="", track_count=2, publish_time=973526400000),
            AlbumEntry(id="18907", name="范特西", artist="周杰伦", pic_url="", track_count=2, publish_time=1000483200000),
        ]

    def get_album(self, album_id, cookie=None):
        if album_id == "18918":
            return (
                AlbumEntry(id="18918", name="Jay", artist="周杰伦", pic_url="", track_count=2, publish_time=973526400000),
                [
                    TrackItem(id="186145", name="可爱女人", artist="周杰伦", duration_ms=239000),
                    TrackItem(id="186146", name="完美主义", artist="周杰伦", duration_ms=244000),
                ],
            )
        return (
            AlbumEntry(id=album_id, name="范特西", artist="周杰伦", pic_url="", track_count=1, publish_time=1000483200000),
            [TrackItem(id="1001", name="简单爱", artist="周杰伦", duration_ms=270000)],
        )


class FakeMirror:
    def __init__(self):
        self.snapshot = MirrorSnapshot(False, False, "", "", "", None)
        self.commands = []

    def get_snapshot(self):
        return self.snapshot

    def send_command(self, action):
        self.commands.append(action)
        return True


class FakePlayer:
    def __init__(self):
        self.tracks = []
        self.track_index = 0
        self.playing = False
        self.stopped = 0

    def start_album(self, tracks, start_index=0):
        self.tracks = list(tracks)
        self.track_index = start_index
        self.playing = True
        return True

    def pause(self):
        self.playing = False
        return True

    def resume(self):
        self.playing = True
        return True

    def next_track(self):
        if not self.tracks:
            return False
        self.track_index = (self.track_index + 1) % len(self.tracks)
        self.playing = True
        return True

    def prev_track(self):
        if not self.tracks:
            return False
        self.track_index = (self.track_index - 1) % len(self.tracks)
        self.playing = True
        return True

    def stop(self):
        self.playing = False
        self.stopped += 1


def _make_client(tmp_path: Path):
    cookie_file = tmp_path / "cookie.local.json"
    cookie_file.write_text('{"cookie": "MUSIC_U=test"}', encoding="utf-8")
    mirror = FakeMirror()
    player = FakePlayer()
    ctrl = PaperCrateController(ncm=FakeNcm(), mirror=mirror, player=player, cookie_file=cookie_file)
    ctrl.refresh_shelves()
    app = create_app(controller=ctrl, enable_background=False)
    return TestClient(app), ctrl, mirror, player


def test_http_endpoints_and_binary_frames(tmp_path):
    client, ctrl, _, _ = _make_client(tmp_path)

    r_health = client.get("/api/health")
    assert r_health.status_code == 200
    assert r_health.json()["crate_count"] == 2
    assert r_health.json()["state"]["publish_time"] == 973526400000

    r_fav = client.get("/favicon.png")
    assert r_fav.status_code == 200
    assert r_fav.headers["content-type"].startswith("image/png")

    r_crate = client.get("/api/shelf?kind=crate")
    assert r_crate.status_code == 200
    assert r_crate.json()["albums"][0]["name"] == "Jay"
    assert r_crate.json()["albums"][0]["publish_time"] == 973526400000

    r_mono = client.get("/api/frame/current?fmt=mono&orient=landscape")
    assert r_mono.status_code == 200
    assert len(r_mono.content) == MONO_BYTES
    assert "X-Frame-Hash" in r_mono.headers

    r_gray = client.get("/api/frame/current?fmt=gray4&orient=portrait")
    assert r_gray.status_code == 200
    assert len(r_gray.content) == GRAY4_BYTES


def test_ws_commands_and_dual_mode_arbitration(tmp_path):
    client, ctrl, mirror, player = _make_client(tmp_path)

    with client.websocket_connect("/ws") as ws:
        init_state = ws.receive_json()
        assert init_state["type"] == "state"
        assert init_state["mode"] == "idle"

        ws.send_json({"action": "select_album", "shelf": "crate", "album_index": 0})
        st = ws.receive_json()
        assert st["mode"] == "album_player"
        assert st["playing"] is True
        assert st["track_title"] == "可爱女人"

        ws.send_json({"action": "pause"})
        st = ws.receive_json()
        assert st["playing"] is False
        assert player.playing is False

        ws.send_json({"action": "play"})
        st = ws.receive_json()
        assert st["playing"] is True
        assert player.playing is True

        ws.send_json({"action": "next_track"})
        st = ws.receive_json()
        assert st["track_index"] == 1
        assert st["track_title"] == "完美主义"

        ws.send_json({"action": "prev_track"})
        st = ws.receive_json()
        assert st["track_index"] == 0
        assert st["track_title"] == "可爱女人"

        # switch_shelf is a no-op now (single personal crate)
        ws.send_json({"action": "switch_shelf"})
        st = ws.receive_json()
        assert st["shelf"] == "crate"

    # External NetEaseMusic playback must stop AlbumPlayer and switch to netease_mirror
    mirror.snapshot = MirrorSnapshot(
        active_netease=True,
        playing=True,
        title="疍家之歌",
        artist="玩具船长",
        album="给阿嬷的情书",
        artwork_bytes=None,
    )
    ctrl.poll_mirror_once()
    assert player.stopped >= 1
    assert ctrl.state.mode == "netease_mirror"
    assert ctrl.state.playing is True
    assert ctrl.state.track_title == "疍家之歌"

    ctrl.handle_command({"action": "pause"})
    assert mirror.commands[-1] == "pause"
    assert ctrl.state.playing is False


def test_portrait_select_and_play_restart_when_resume_false(tmp_path):
    client, ctrl, _, player = _make_client(tmp_path)

    # Selecting in portrait mode loads album in paused state without starting playback
    st = ctrl.handle_command({"action": "select_album", "shelf": "crate", "album_index": 0, "posture": "portrait"})
    assert st["mode"] == "album_player"
    assert st["playing"] is False
    assert player.playing is False

    # Rotating to landscape sends play and starts the selected album cleanly
    st = ctrl.handle_command({"action": "play", "shelf": "crate", "album_index": 0, "posture": "landscape"})
    assert st["mode"] == "album_player"
    assert st["playing"] is True
    assert player.playing is True

    # If underlying afplay died/stopped (resume returns False), play must re-start album
    player.resume = lambda: False
    player.playing = False
    ctrl.state.playing = False
    st = ctrl.handle_command({"action": "play", "shelf": "crate", "album_index": 0, "posture": "landscape"})
    assert st["playing"] is True
    assert player.playing is True
