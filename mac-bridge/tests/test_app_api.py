from pathlib import Path
from fastapi.testclient import TestClient

from papercrate.album_player import TrackItem
from papercrate.app import create_app
from papercrate.controller import AlbumEntry, PaperCrateController, _neighbor_album_indices
from papercrate.epd_renderer import (
    DEFAULT_PROFILE,
    GRAY4_BYTES,
    MONO_BYTES,
    PICO_GRAY16_BYTES,
    PICO_MONO_BYTES,
    PICO_PROFILE,
)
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

    def play_track(self, index):
        if not 0 <= index < len(self.tracks):
            return False
        self.track_index = index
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
    ctrl = PaperCrateController(
        ncm=FakeNcm(),
        mirror=mirror,
        player=player,
        cookie_file=cookie_file,
        cover_cache_dir=tmp_path / "covers",
    )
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


def test_explicit_autoplay_flag_overrides_legacy_posture_rule(tmp_path):
    client, ctrl, _, player = _make_client(tmp_path)

    # Sticky: landscape shelf dwell cues the album without playing
    st = ctrl.handle_command(
        {"action": "select_album", "shelf": "crate", "album_index": 0, "posture": "landscape", "autoplay": False}
    )
    assert st["playing"] is False
    assert player.playing is False

    # Sticky: rotating to portrait with a pending preview selects and plays
    st = ctrl.handle_command(
        {"action": "select_album", "shelf": "crate", "album_index": 0, "posture": "portrait", "autoplay": True}
    )
    assert st["playing"] is True
    assert player.playing is True

    # Wire validation keeps the flag and rejects non-boolean values
    ok = client.post("/api/cmd", json={"action": "heartbeat", "autoplay": True})
    assert ok.status_code == 200
    bad = client.post("/api/cmd", json={"action": "select_album", "album_index": 0, "autoplay": "yes"})
    assert bad.status_code == 400


def test_telemetry_changes_invalidate_display_frame(tmp_path):
    client, ctrl, _, _ = _make_client(tmp_path)

    def heartbeat(battery_pct, ext_pwr):
        return client.post("/api/cmd", json={
            "action": "heartbeat", "battery_pct": battery_pct, "ext_pwr": ext_pwr, "posture": "portrait",
        }).json()["frame_ver"]

    initial = heartbeat(50, False)
    assert heartbeat(50, False) == initial
    assert heartbeat(70, False) == initial + 1
    assert heartbeat(70, True) == initial + 2
    assert heartbeat(None, True) == initial + 3
    assert ctrl.build_render_model().battery_pct is None


def test_mirror_loses_artwork_and_yields_after_source_is_gone(tmp_path):
    client, ctrl, mirror, player = _make_client(tmp_path)
    mirror.snapshot = MirrorSnapshot(True, True, "Track A", "Artist", "Album A", b"cover A")
    ctrl.poll_mirror_once()
    assert ctrl.build_render_model().cover_bytes == b"cover A"

    mirror.snapshot = MirrorSnapshot(True, True, "Track B", "Artist", "Album B", None)
    ctrl.poll_mirror_once()
    assert ctrl.build_render_model().cover_bytes is None

    mirror.snapshot = MirrorSnapshot(False, False, "", "", "", None)
    ctrl.poll_mirror_once(require_running_app=True)
    assert ctrl.state.mode == "idle"
    assert not ctrl.state.playing
    assert client.post("/api/cmd", json={"action": "play"}).json()["mode"] == "album_player"
    assert player.playing


def test_shelf_changes_keep_playing_album_and_reject_stale_preview_and_selection(tmp_path):
    client, ctrl, _, _ = _make_client(tmp_path)
    chosen = ctrl.select_album("crate", 0)
    previous = chosen["shelf_ver"]
    requested = client.get("/api/shelf?kind=crate").json()
    assert requested["shelf_ver"] == previous
    assert requested["albums"][0]["id"] == chosen["album_id"]

    flipped = list(reversed(ctrl.shelves["crate"]))
    ctrl.ncm.get_crate = lambda _: flipped
    ctrl.refresh_shelves()
    current = ctrl.get_state_dict()
    assert current["shelf_ver"] != previous
    assert current["album_id"] == chosen["album_id"]
    assert current["album_index"] == len(flipped) - 1
    assert client.get(f"/api/shelf/crate/0/frame?shelf_ver={previous}").status_code == 409
    assert client.get(f"/api/shelf/crate/0/frame?shelf_ver={current['shelf_ver']}").status_code == 200
    stale = client.post("/api/cmd", json={"action": "select_album", "album_index": 0, "shelf_ver": previous})
    assert stale.json()["album_id"] == chosen["album_id"]
    fresh = client.post("/api/cmd", json={"action": "select_album", "album_index": 0, "shelf_ver": current["shelf_ver"]})
    assert fresh.json()["album_id"] == flipped[0].id

def test_read_pico_profile_capabilities_frames_and_rejections(tmp_path):
    client, _, _, _ = _make_client(tmp_path)

    r_health = client.get("/api/health")
    assert r_health.status_code == 200
    h = r_health.json()
    assert h["protocol_version"] == 2
    assert DEFAULT_PROFILE in h["profiles"]
    assert PICO_PROFILE in h["profiles"]

    r_cap = client.get("/api/capabilities")
    assert r_cap.status_code == 200
    cap = r_cap.json()
    assert cap["protocol_version"] == 2
    assert cap["default_profile"] == DEFAULT_PROFILE
    assert cap["profiles"][DEFAULT_PROFILE]["formats"]["mono"]["bytes"] == MONO_BYTES
    assert cap["profiles"][DEFAULT_PROFILE]["formats"]["gray4"]["bytes"] == GRAY4_BYTES
    assert cap["profiles"][PICO_PROFILE]["wire_size"] == [1216, 684]
    assert cap["profiles"][PICO_PROFILE]["formats"]["mono"]["bytes"] == PICO_MONO_BYTES
    assert cap["profiles"][PICO_PROFILE]["formats"]["gray16"]["bytes"] == PICO_GRAY16_BYTES

    # Legacy Sticky request without profile stays unchanged
    r_sticky = client.get("/api/frame/current?fmt=gray4&orient=landscape")
    assert r_sticky.status_code == 200
    assert len(r_sticky.content) == GRAY4_BYTES
    assert r_sticky.headers["X-Display-Profile"] == DEFAULT_PROFILE
    assert r_sticky.headers["X-Frame-Bytes"] == str(GRAY4_BYTES)

    # Read Pico mono & gray16 frames
    r_pico_mono = client.get(f"/api/shelf/crate/0/frame?profile={PICO_PROFILE}&fmt=mono&orient=portrait")
    assert r_pico_mono.status_code == 200
    assert len(r_pico_mono.content) == PICO_MONO_BYTES
    assert r_pico_mono.headers["X-Display-Profile"] == PICO_PROFILE
    assert r_pico_mono.headers["X-Frame-Width"] == "1216"
    assert r_pico_mono.headers["X-Frame-Height"] == "684"
    assert r_pico_mono.headers["X-Frame-Bytes"] == str(PICO_MONO_BYTES)

    r_pico_gray = client.get(f"/api/frame/current?profile={PICO_PROFILE}&fmt=gray16&orient=landscape")
    assert r_pico_gray.status_code == 200
    assert len(r_pico_gray.content) == PICO_GRAY16_BYTES
    assert r_pico_gray.headers["X-Display-Profile"] == PICO_PROFILE
    assert r_pico_gray.headers["X-Frame-Bytes"] == str(PICO_GRAY16_BYTES)

    # Preview PNG defaults to gray16 for read-pico-v1
    r_prev = client.get(f"/api/preview.png?profile={PICO_PROFILE}&orient=portrait")
    assert r_prev.status_code == 200
    assert r_prev.headers["content-type"].startswith("image/png")

    # Unknown profile and mismatched (profile, fmt) are rejected with 400
    assert client.get("/api/frame/current?profile=unknown-v1&fmt=mono&orient=landscape").status_code == 400
    assert client.get(f"/api/frame/current?profile={PICO_PROFILE}&fmt=gray4&orient=landscape").status_code == 400
    assert client.get(f"/api/frame/current?profile={DEFAULT_PROFILE}&fmt=gray16&orient=landscape").status_code == 400
    assert client.get(f"/api/shelf/crate/0/frame?profile={PICO_PROFILE}&fmt=gray4&orient=portrait").status_code == 400
    assert client.get("/api/preview.png?profile=unknown-v1&orient=portrait").status_code == 400


def test_language_switching_persistence_and_console(tmp_path):
    client, ctrl, mirror, player = _make_client(tmp_path)

    r_health = client.get("/api/health")
    assert r_health.status_code == 200
    assert r_health.json()["language"] == "zh"

    zh_frame = client.get("/api/frame/current?fmt=gray4&orient=portrait")
    assert zh_frame.status_code == 200
    zh_ver = int(zh_frame.headers["X-Frame-Ver"])
    zh_hash = zh_frame.headers["X-Frame-Hash"]

    # Switch to English via /api/settings/language
    r_lang = client.post("/api/settings/language", json={"language": "en"})
    assert r_lang.status_code == 200
    assert r_lang.json()["language"] == "en"
    assert r_lang.json()["frame_ver"] == zh_ver + 1
    assert client.get("/api/health").json()["language"] == "en"

    en_frame = client.get("/api/frame/current?fmt=gray4&orient=portrait")
    assert en_frame.status_code == 200
    assert int(en_frame.headers["X-Frame-Ver"]) == zh_ver + 1
    assert en_frame.headers["X-Frame-Hash"] != zh_hash

    # Invalid language is rejected with 400
    assert client.post("/api/settings/language", json={"language": "fr"}).status_code == 400

    # Admin config endpoint also switches language
    r_cfg = client.post("/api/admin/config", json={"language": "zh-Hans"})
    assert r_cfg.status_code == 200
    assert r_cfg.json()["language"] == "zh"

    # Persist English and verify a fresh controller loads it from settings.json
    assert client.post("/api/settings/language", json={"language": "en"}).status_code == 200
    cookie_file = tmp_path / "cookie.local.json"
    ctrl2 = PaperCrateController(ncm=FakeNcm(), mirror=mirror, player=player, cookie_file=cookie_file)
    assert ctrl2.get_language() == "en"

    # Web Console serves language switcher and bilingual dictionary
    r_html = client.get("/")
    assert r_html.status_code == 200
    assert "selLang" in r_html.text
    assert "Rotate Preview" in r_html.text
    assert "横屏/竖屏预览" in r_html.text


def test_coverflow_neighbor_indices_and_landscape_endpoints(tmp_path):
    assert _neighbor_album_indices(0, 1) == ([], [])
    assert _neighbor_album_indices(0, 2) == ([], [1])
    assert _neighbor_album_indices(1, 2) == ([0], [])
    assert _neighbor_album_indices(0, 3) == ([2], [1])
    assert _neighbor_album_indices(2, 4) == ([1], [3])
    assert _neighbor_album_indices(0, 5) == ([4, 3], [1, 2])
    assert _neighbor_album_indices(3, 5) == ([2, 1], [4, 0])

    client, ctrl, mirror, _ = _make_client(tmp_path)

    # Seed 5 albums with distinct pre-cached covers so no network calls occur
    albums = [
        AlbumEntry(id=f"alb{i}", name=f"Album {i}", artist="Artist", pic_url="", track_count=5)
        for i in range(5)
    ]
    for i, a in enumerate(albums):
        p = ctrl.cover_cache_dir / f"album_{a.id}.jpg"
        from PIL import Image as PilImage, ImageDraw as PilDraw
        import io as pyio
        buf = pyio.BytesIO()
        im = PilImage.new("L", (128, 128), i * 50)
        PilDraw.Draw(im).line([(0, 0), (127, 127)], fill=255 - i * 40, width=7)
        im.save(buf, format="PNG")
        assert len(buf.getvalue()) > 256
        p.write_bytes(buf.getvalue())

    with ctrl._lock:
        ctrl.shelves["crate"] = albums
        ctrl.state.album_count = 5
        ctrl.state.album_index = 2
        ctrl.state.album_id = "alb2"

    rm = ctrl.build_render_model(shelf_kind="crate", index=2, include_neighbors=True)
    assert len(rm.prev_covers) == 2 and len(rm.next_covers) == 2
    assert rm.prev_covers[0] == (ctrl.cover_cache_dir / "album_alb1.jpg").read_bytes()
    assert rm.prev_covers[1] == (ctrl.cover_cache_dir / "album_alb0.jpg").read_bytes()
    assert rm.next_covers[0] == (ctrl.cover_cache_dir / "album_alb3.jpg").read_bytes()
    assert rm.next_covers[1] == (ctrl.cover_cache_dir / "album_alb4.jpg").read_bytes()

    # netease_mirror mode leaves neighbor wings empty
    with ctrl._lock:
        ctrl.state.mode = "netease_mirror"
    rm_mirror = ctrl.build_render_model(include_neighbors=True)
    assert rm_mirror.prev_covers == ()
    assert rm_mirror.next_covers == ()

    with ctrl._lock:
        ctrl.state.mode = "album_player"

    r_mono = client.get("/api/shelf/crate/0/frame?orient=landscape&fmt=mono")
    assert r_mono.status_code == 200
    assert len(r_mono.content) == MONO_BYTES

    r_gray4 = client.get("/api/frame/current?orient=landscape&fmt=gray4")
    assert r_gray4.status_code == 200
    assert len(r_gray4.content) == GRAY4_BYTES


def test_play_track_jumps_within_current_album_and_up_next_follows(tmp_path):
    client, ctrl, _, player = _make_client(tmp_path)
    ctrl.handle_command(
        {"action": "select_album", "shelf": "crate", "album_index": 0, "posture": "portrait", "autoplay": True}
    )
    assert ctrl.build_render_model().up_next == ("完美主义",)

    st = client.post("/api/cmd", json={"action": "play_track", "album_index": 0, "track_index": 1}).json()
    assert st["track_index"] == 1
    assert st["track_title"] == "完美主义"
    assert player.track_index == 1
    assert ctrl.build_render_model().up_next == ()

    # A tap made against another album, or past the end of this one, is ignored.
    before = ctrl.state.frame_ver
    assert client.post("/api/cmd", json={"action": "play_track", "album_index": 1, "track_index": 0}).json()[
        "track_index"] == 1
    assert client.post("/api/cmd", json={"action": "play_track", "album_index": 0, "track_index": 9}).json()[
        "track_index"] == 1
    assert ctrl.state.frame_ver == before


def test_play_track_wire_validation(tmp_path):
    client, _, _, _ = _make_client(tmp_path)
    assert client.post("/api/cmd", json={"action": "play_track", "album_index": 0}).status_code == 400
    assert client.post("/api/cmd", json={"action": "play_track", "track_index": "1"}).status_code == 400
    assert client.post("/api/cmd", json={"action": "play_track", "track_index": -1}).status_code == 400


def test_up_next_is_empty_outside_the_loaded_album(tmp_path):
    _, ctrl, _, _ = _make_client(tmp_path)
    assert ctrl.build_render_model().up_next == ()  # nothing loaded yet
    assert ctrl.build_render_model(shelf_kind="crate", index=1).up_next == ()  # shelf preview
