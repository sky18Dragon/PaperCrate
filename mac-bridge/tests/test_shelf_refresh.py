import threading
import time

from fastapi.testclient import TestClient

import papercrate.app as app_module
from papercrate.app import create_app
from papercrate.controller import AlbumEntry, PaperCrateController


class FakeNcm:
    def __init__(self):
        self.failing = False
        self.gate = None
        self.entered = threading.Event()
        self.crate_calls = 0

    def wait_ready(self, timeout_s=6.0):
        return True

    def get_crate(self, cookie, limit=30):
        self.crate_calls += 1
        self.entered.set()
        if self.gate is not None:
            assert self.gate.wait(5)
        if self.failing:
            raise RuntimeError("upstream timeout")
        return [AlbumEntry(id=f"{cookie}-{i}", name=f"Album {i}", artist="A", pic_url="", publish_time=1) for i in range(5)]

    def get_album(self, album_id, cookie=None):
        if self.failing:
            raise RuntimeError("upstream timeout")
        return AlbumEntry(id=album_id, name="Public", artist="A", pic_url="", publish_time=1), []


class FakeMirror:
    def get_snapshot(self, require_running_app=False):
        return None


class FakePlayer:
    tracks = []
    track_index = 0

    def stop(self):
        pass


def _controller(tmp_path, cookie="user"):
    ctrl = PaperCrateController(
        ncm=FakeNcm(),
        mirror=FakeMirror(),
        player=FakePlayer(),
        cookie_file=tmp_path / "cookie.json",
        cover_cache_dir=tmp_path / "covers",
    )
    ctrl._cookie = cookie
    return ctrl


def _ids(ctrl):
    return [a["id"] for a in ctrl.get_shelf()]


def _wait_for(predicate, timeout_s=5.0):
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(0.01)
    return False


def test_failed_refresh_keeps_shelf_and_requests_retry(tmp_path):
    ctrl = _controller(tmp_path)
    assert ctrl.shelf_refresh_needed
    ctrl.refresh_shelves()
    before, state = _ids(ctrl), ctrl.get_state_dict()
    assert len(before) == 5 and not ctrl.shelf_refresh_needed

    ctrl.ncm.failing = True
    assert ctrl.refresh_shelves() == {"crate": 5}
    assert _ids(ctrl) == before
    assert ctrl.get_state_dict() == state
    assert ctrl.shelf_refresh_needed

    ctrl.ncm.failing = False
    ctrl.refresh_shelves()
    assert not ctrl.shelf_refresh_needed


def test_logout_never_keeps_private_shelf_when_upstream_fails(tmp_path):
    ctrl = _controller(tmp_path)
    ctrl.refresh_shelves()
    ctrl.ncm.failing = True
    ctrl.logout()
    assert _ids(ctrl) == []
    assert ctrl.shelf_refresh_needed


def test_refresh_started_before_logout_is_discarded(tmp_path):
    ctrl = _controller(tmp_path)
    ctrl.ncm.gate = threading.Event()
    worker = threading.Thread(target=ctrl.refresh_shelves)
    worker.start()
    assert ctrl.ncm.entered.wait(5)
    ctrl.logout()
    ctrl.ncm.gate.set()
    worker.join(5)
    assert _ids(ctrl) and not any(i.startswith("user-") for i in _ids(ctrl))


def test_startup_serves_before_shelf_loads_and_retries(tmp_path, monkeypatch):
    monkeypatch.setattr(app_module, "_SHELF_RETRY_MIN_S", 0.05)
    monkeypatch.setattr(app_module.MdnsManager, "register", lambda *a, **k: None)
    monkeypatch.setattr(app_module.MdnsManager, "unregister", lambda *a, **k: None)
    ctrl = _controller(tmp_path)
    ctrl.ncm.gate = threading.Event()
    ctrl.ncm.failing = True
    with TestClient(create_app(controller=ctrl, enable_background=True)) as client:
        assert ctrl.ncm.entered.wait(5)
        assert client.get("/api/health").status_code == 200
        assert _ids(ctrl) == []
        ctrl.ncm.gate.set()
        assert _wait_for(lambda: ctrl.ncm.crate_calls >= 2)
        ctrl.ncm.failing = False
        assert _wait_for(lambda: len(_ids(ctrl)) == 5)
        assert not ctrl.shelf_refresh_needed
