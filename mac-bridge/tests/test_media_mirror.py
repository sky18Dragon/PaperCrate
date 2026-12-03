import json
import subprocess

from papercrate.media_mirror import MediaMirror


def test_media_mirror_missing_binary_degrades_gracefully():
    mirror = MediaMirror(binary_path="/nonexistent/path/media-control", enabled=True)
    cap = mirror.probe_capability(force=True)
    assert cap.available is False
    assert cap.status == "missing"
    assert mirror.get_snapshot() is None
    assert mirror.send_command("play") is False


def test_media_mirror_disabled_skips_execution(tmp_path):
    fake_bin = tmp_path / "media-control"
    fake_bin.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    fake_bin.chmod(0o755)

    mirror = MediaMirror(binary_path=str(fake_bin), enabled=False)
    cap = mirror.probe_capability(force=True)
    assert cap.status == "disabled"
    assert cap.available is False
    assert mirror.get_snapshot() is None


def test_media_mirror_uses_correct_cli_subcommands_and_guards_target_bundle(tmp_path, monkeypatch):
    fake_bin = tmp_path / "media-control"
    fake_bin.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    fake_bin.chmod(0o755)

    calls: list[list[str]] = []
    current_bundle = {"id": "com.apple.Music"}

    def fake_run(binary, args, timeout=3.0):
        calls.append(list(args))
        if args == ["version"]:
            return subprocess.CompletedProcess([binary, *args], 0, "media-control 0.9.1\n", "")
        if args == ["test"]:
            return subprocess.CompletedProcess([binary, *args], 0, "", "")
        if args == ["get"]:
            payload = {
                "bundleIdentifier": current_bundle["id"],
                "playing": True,
                "title": "Track",
                "artist": "Artist",
                "album": "Album",
            }
            return subprocess.CompletedProcess([binary, *args], 0, json.dumps(payload), "")
        return subprocess.CompletedProcess([binary, *args], 0, "", "")

    mirror = MediaMirror(binary_path=str(fake_bin), enabled=True)
    monkeypatch.setattr(mirror, "_run_tool", fake_run)

    # Must NOT control Apple Music or other apps
    assert mirror.send_command("next_track") is False
    assert ["next-track"] not in calls

    # When NetEase Music is active, maps next_track -> next-track & prev_track -> previous-track
    current_bundle["id"] = "com.netease.163music"
    assert mirror.send_command("next_track") is True
    assert mirror.send_command("prev_track") is True
    assert ["next-track"] in calls
    assert ["previous-track"] in calls
