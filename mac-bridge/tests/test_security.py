from pathlib import Path
from types import SimpleNamespace
from fastapi.testclient import TestClient

from papercrate.app import create_app
from papercrate.controller import AlbumEntry, PaperCrateController
from papercrate.media_mirror import MirrorSnapshot


class _FakeNcm:
    def get_crate(self, cookie, limit=30):
        return [AlbumEntry(id="18918", name="<script>alert(1)</script>", artist="周杰伦", pic_url="")]

    def get_album(self, album_id, cookie=None):
        return AlbumEntry(id=album_id, name="Jay", artist="周杰伦", pic_url=""), []


class _FakeMirror:
    def get_snapshot(self, require_running_app=False):
        return MirrorSnapshot(False, False, "", "", "", None)

    def send_command(self, action):
        return False


def _make_secured_client(tmp_path: Path, admin_token: str = "adm-secret", device_token: str = ""):
    cookie_file = tmp_path / "cookie.local.json"
    cookie_file.write_text('{"cookie": "MUSIC_U=test"}', encoding="utf-8")
    ctrl = PaperCrateController(ncm=_FakeNcm(), mirror=_FakeMirror(), cookie_file=cookie_file)
    ctrl.refresh_shelves()
    app = create_app(
        controller=ctrl,
        enable_background=False,
        admin_token=admin_token,
        device_token=device_token,
    )
    return TestClient(app), ctrl


def test_admin_endpoints_require_token_and_block_cross_origin(tmp_path):
    client, ctrl = _make_secured_client(tmp_path, admin_token="adm-secret")

    # Missing admin token on /api/admin/status -> 403
    assert client.get("/api/admin/status").status_code == 403

    # Valid admin token -> 200 with rich metadata
    r = client.get("/api/admin/status", headers={"X-PaperCrate-Admin-Token": "adm-secret"})
    assert r.status_code == 200
    body = r.json()
    assert body["ok"] is True
    assert body["security"]["console_loopback_only"] is True
    assert body["device"]["connected"] is False

    # Cross-origin POST to /api/auth/logout without admin token -> 403
    r_csrf = client.post(
        "/api/auth/logout",
        headers={"Origin": "https://evil.example.com", "Sec-Fetch-Site": "cross-site"},
    )
    assert r_csrf.status_code == 403

    # Same-origin loopback logout -> 200 and clears auth
    r_logout = client.post(
        "/api/auth/logout",
        headers={"Origin": "http://127.0.0.1:8787", "Sec-Fetch-Site": "same-origin"},
    )
    assert r_logout.status_code == 200
    assert ctrl.has_auth is False


def test_host_header_and_command_validation(tmp_path):
    client, _ = _make_secured_client(tmp_path)

    # Unexpected Host header on console route -> 403
    r_host = client.get("/", headers={"Host": "evil.attacker.com"})
    assert r_host.status_code == 403

    # Valid loopback console returns CSP + safe DOM code (no raw innerHTML album interpolation)
    r_ok = client.get("/")
    assert r_ok.status_code == 200
    assert "Content-Security-Policy" in r_ok.headers
    assert "textContent" in r_ok.text

    # Invalid command action rejected
    r_bad_cmd = client.post("/api/cmd", json={"action": "rm_rf"})
    assert r_bad_cmd.status_code == 400


def test_device_activity_tracking_and_health_size_budget(tmp_path):
    client, ctrl = _make_secured_client(tmp_path)

    # Loopback testclient does not fabricate a hardware device connection
    assert ctrl.get_device_status()["connected"] is False

    # Simulated Sticky LAN client activity marks device connected with telemetry
    ctrl.record_device_activity("192.168.1.55", "ws")
    ctrl.handle_command({"action": "heartbeat", "posture": "landscape", "battery_pct": 88, "ext_pwr": True})
    dev = ctrl.get_device_status()
    assert dev["connected"] is True
    assert dev["last_client_ip"] == "192.168.1.55"
    assert dev["battery_pct"] == 88

    # /api/health must fit comfortably inside Sticky firmware's char resp[1024]
    r_health = client.get("/api/health")
    assert r_health.status_code == 200
    assert len(r_health.content) < 768
