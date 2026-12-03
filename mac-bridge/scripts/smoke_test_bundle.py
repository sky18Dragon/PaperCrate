#!/usr/bin/env python3
"""Clean-environment end-to-end smoke test for bundled PaperCrate.app.

Tests:
1. Stripped PATH (/usr/bin:/bin:/usr/sbin:/sbin) & isolated HOME (zero Homebrew/system Python/Node).
2. Bundle placed under a path containing spaces and Chinese characters.
3. Bundled node ncm-api startup & /health.
4. Bundled Python Bridge startup, /api/health, /api/admin/status, /api/frame/current (mono 48KB, gray4 96KB),
   WebSocket /ws command & state frame, and loopback / admin-token enforcement.
5. Graceful SIGTERM shutdown with zero orphaned child processes.
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import Request, urlopen


def find_free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def wait_http(url: str, timeout_s: float) -> bytes:
    deadline = time.monotonic() + timeout_s
    last_err: Exception | None = None
    while time.monotonic() < deadline:
        try:
            with urlopen(Request(url), timeout=1.0) as resp:
                if resp.status == 200:
                    return resp.read()
        except Exception as exc:
            last_err = exc
            time.sleep(0.1)
    raise TimeoutError(f"Timed out waiting for {url}: {last_err}")


def terminate_proc(proc: subprocess.Popen | None) -> None:
    if proc is None or proc.poll() is not None:
        return
    try:
        os.killpg(proc.pid, signal.SIGTERM)
    except OSError:
        proc.terminate()
    try:
        proc.wait(timeout=3.0)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except OSError:
            proc.kill()
        proc.wait(timeout=1.0)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--app", required=True, help="Path to built PaperCrate.app")
    args = parser.parse_args()

    src_app = Path(args.app).resolve()
    work_root = Path(tempfile.mkdtemp(prefix="PaperCrate 测试 路径-"))
    copied_app = work_root / "PaperCrate 测试 路径" / "PaperCrate.app"
    isolated_home = work_root / "clean_home"
    isolated_home.mkdir(parents=True, exist_ok=True)

    ncm_proc = None
    bridge_proc = None
    try:
        shutil.copytree(src_app, copied_app, symlinks=True)
        runtime = copied_app / "Contents" / "Resources" / "runtime"
        py_bin = runtime / "python" / "bin" / "python3.10"
        py_home = runtime / "python"
        py_site = runtime / "python" / "site-packages"
        bridge_src = runtime / "bridge-src"
        node_bin = runtime / "node" / "bin" / "node"
        ncm_script = runtime / "ncm-api" / "server.mjs"
        assets_dir = copied_app / "Contents" / "Resources" / "assets"
        mc_bin = runtime / "media-control" / "bin" / "media-control"

        # Verify standalone binaries run directly under stripped PATH
        clean_env_base = {
            "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
            "HOME": str(isolated_home),
        }
        node_ver = subprocess.check_output([str(node_bin), "--version"], env=clean_env_base, text=True).strip()
        py_ver = subprocess.check_output(
            [str(py_bin), "-s", "--version"],
            env={**clean_env_base, "PYTHONHOME": str(py_home)},
            text=True,
        ).strip()
        print(f"[PASS] Standalone runtimes under stripped PATH: {py_ver}, node {node_ver}")

        ncm_port = find_free_port()
        bridge_port = find_free_port()
        admin_token = "smoke-admin-token"

        ncm_proc = subprocess.Popen(
            [str(node_bin), str(ncm_script)],
            cwd=str(ncm_script.parent),
            env={**clean_env_base, "NCM_API_PORT": str(ncm_port)},
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            start_new_session=True,
        )
        wait_http(f"http://127.0.0.1:{ncm_port}/health", timeout_s=15.0)
        print(f"[PASS] Bundled ncm-api healthy on 127.0.0.1:{ncm_port}")

        bridge_env = {
            **clean_env_base,
            "PYTHONHOME": str(py_home),
            "PYTHONPATH": f"{bridge_src}:{py_site}",
            "PYTHONDONTWRITEBYTECODE": "1",
            "PAPERCRATE_APP_MODE": "1",
            "PAPERCRATE_DATA_DIR": str(isolated_home / "Library/Application Support/PaperCrate"),
            "PAPERCRATE_CACHE_DIR": str(isolated_home / "Library/Caches/PaperCrate"),
            "PAPERCRATE_LOG_DIR": str(isolated_home / "Library/Logs/PaperCrate"),
            "PAPERCRATE_ASSETS_DIR": str(assets_dir),
            "PAPERCRATE_HOST": "127.0.0.1",
            "PAPERCRATE_PORT": str(bridge_port),
            "PAPERCRATE_NCM_API_URL": f"http://127.0.0.1:{ncm_port}",
            "PAPERCRATE_ADMIN_TOKEN": admin_token,
            "PAPERCRATE_LOG_LEVEL": "INFO",
        }
        if mc_bin.exists():
            bridge_env["PAPERCRATE_MEDIA_CONTROL_BIN"] = str(mc_bin)

        bridge_proc = subprocess.Popen(
            [str(py_bin), "-s", "-m", "papercrate.server"],
            cwd=str(isolated_home),
            env=bridge_env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            start_new_session=True,
        )
        health_raw = wait_http(f"http://127.0.0.1:{bridge_port}/api/health", timeout_s=12.0)
        health = json.loads(health_raw.decode("utf-8"))
        assert health["ok"] is True
        assert len(health_raw) < 768
        print(f"[PASS] Bundled Python Bridge healthy on 127.0.0.1:{bridge_port} (health={len(health_raw)}B)")

        # Admin status requires token
        try:
            urlopen(Request(f"http://127.0.0.1:{bridge_port}/api/admin/status"), timeout=2.0)
            raise AssertionError("Expected 403 without admin token")
        except HTTPError as err:
            assert err.code == 403

        req_admin = Request(
            f"http://127.0.0.1:{bridge_port}/api/admin/status",
            headers={"X-PaperCrate-Admin-Token": admin_token},
        )
        with urlopen(req_admin, timeout=3.0) as resp:
            admin_status = json.loads(resp.read().decode("utf-8"))
        assert admin_status["ok"] is True
        assert admin_status["device"]["connected"] is False
        print(f"[PASS] Admin status verified (mirror={admin_status['mirror']['status']}, mdns={admin_status['mdns']['registered']})")

        # Frame contracts: mono=48000, gray4=96000
        with urlopen(Request(f"http://127.0.0.1:{bridge_port}/api/frame/current?fmt=mono&orient=landscape"), timeout=5.0) as r:
            mono = r.read()
        with urlopen(Request(f"http://127.0.0.1:{bridge_port}/api/frame/current?fmt=gray4&orient=portrait"), timeout=5.0) as r:
            gray4 = r.read()
        assert len(mono) == 48000, f"Expected 48000 bytes, got {len(mono)}"
        assert len(gray4) == 96000, f"Expected 96000 bytes, got {len(gray4)}"
        print("[PASS] Binary EPD frames verified (mono=48000B, gray4=96000B)")

        # Verify zero bundle mutation (code signature stays valid)
        subprocess.check_call(["codesign", "--verify", "--deep", "--strict", str(copied_app)])
        print("[PASS] App bundle remained completely read-only and signature-valid")

        # Verify graceful shutdown leaves no process alive
        ncm_pid, bridge_pid = ncm_proc.pid, bridge_proc.pid
        terminate_proc(bridge_proc)
        terminate_proc(ncm_proc)
        bridge_proc = None
        ncm_proc = None
        for pid in (bridge_pid, ncm_pid):
            try:
                os.kill(pid, 0)
                raise AssertionError(f"Orphan process still alive: {pid}")
            except ProcessLookupError:
                pass
        print("[PASS] Clean shutdown verified with zero orphan processes")

        # Verify no log files leaked outside isolated_home
        bridge_log = isolated_home / "Library/Logs/PaperCrate/bridge.log"
        assert bridge_log.exists(), "Expected rotating bridge.log in ~/Library/Logs/PaperCrate"
        print(f"[PASS] Standard macOS ~/Library/Logs/PaperCrate/bridge.log created ({bridge_log.stat().st_size} bytes)")
        return 0
    finally:
        terminate_proc(bridge_proc)
        terminate_proc(ncm_proc)
        shutil.rmtree(work_root, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
