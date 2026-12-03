#!/usr/bin/env python3
"""Measure cold-start latency, idle CPU/RSS, rendering performance, and cleanup of bundled PaperCrate services."""
from __future__ import annotations

import argparse
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.request import Request, urlopen


def find_free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def sample_ps(pids: list[int]) -> dict[int, tuple[float, float]]:
    """Return {pid: (cpu_pct, rss_mb)} via /bin/ps."""
    pid_arg = ",".join(str(p) for p in pids)
    out = subprocess.check_output(["/bin/ps", "-p", pid_arg, "-o", "pid=,%cpu=,rss="], text=True)
    result: dict[int, tuple[float, float]] = {}
    for line in out.strip().splitlines():
        parts = line.split()
        if len(parts) >= 3:
            pid = int(parts[0])
            cpu = float(parts[1])
            rss_kb = float(parts[2])
            result[pid] = (cpu, rss_kb / 1024.0)
    return result


def wait_http(url: str, timeout_s: float) -> float:
    t0 = time.monotonic()
    deadline = t0 + timeout_s
    while time.monotonic() < deadline:
        try:
            with urlopen(Request(url), timeout=1.0) as resp:
                if resp.status == 200:
                    return time.monotonic() - t0
        except Exception:
            time.sleep(0.05)
    raise TimeoutError(f"Timed out waiting for {url}")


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
    parser.add_argument("--app", required=True, help="Path to PaperCrate.app")
    parser.add_argument("--idle-seconds", type=int, default=10)
    args = parser.parse_args()

    app_dir = Path(args.app).resolve()
    runtime = app_dir / "Contents" / "Resources" / "runtime"
    py_bin = runtime / "python" / "bin" / "python3.10"
    py_home = runtime / "python"
    py_site = runtime / "python" / "site-packages"
    bridge_src = runtime / "bridge-src"
    node_bin = runtime / "node" / "bin" / "node"
    ncm_script = runtime / "ncm-api" / "server.mjs"
    assets_dir = app_dir / "Contents" / "Resources" / "assets"
    mc_bin = runtime / "media-control" / "bin" / "media-control"

    isolated_home = Path(tempfile.mkdtemp(prefix="papercrate-bench-"))
    ncm_proc = None
    bridge_proc = None
    try:
        ncm_port = find_free_port()
        bridge_port = find_free_port()
        admin_token = "bench-admin-token"

        clean_env_base = {
            "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
            "HOME": str(isolated_home),
        }

        t_start = time.monotonic()
        ncm_env = {**clean_env_base, "NCM_API_PORT": str(ncm_port)}
        ncm_proc = subprocess.Popen(
            [str(node_bin), str(ncm_script)],
            cwd=str(ncm_script.parent),
            env=ncm_env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )
        wait_http(f"http://127.0.0.1:{ncm_port}/health", timeout_s=8.0)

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
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )
        wait_http(f"http://127.0.0.1:{bridge_port}/api/health", timeout_s=12.0)
        cold_start_s = time.monotonic() - t_start

        # Warm frame render vs cached hit
        t_r0 = time.monotonic()
        with urlopen(Request(f"http://127.0.0.1:{bridge_port}/api/frame/current?fmt=gray4&orient=landscape"), timeout=5.0) as r:
            first_bytes = r.read()
        render_uncached_ms = (time.monotonic() - t_r0) * 1000.0

        t_r1 = time.monotonic()
        with urlopen(Request(f"http://127.0.0.1:{bridge_port}/api/frame/current?fmt=gray4&orient=landscape"), timeout=5.0) as r:
            cached_bytes = r.read()
        render_cached_ms = (time.monotonic() - t_r1) * 1000.0
        assert len(first_bytes) == 96000 and first_bytes == cached_bytes

        # Idle sampling
        time.sleep(2.0)
        samples_cpu: list[float] = []
        samples_rss: list[float] = []
        ncm_rss_list: list[float] = []
        py_rss_list: list[float] = []
        for _ in range(args.idle_seconds):
            ps_map = sample_ps([ncm_proc.pid, bridge_proc.pid])
            ncm_cpu, ncm_rss = ps_map.get(ncm_proc.pid, (0.0, 0.0))
            py_cpu, py_rss = ps_map.get(bridge_proc.pid, (0.0, 0.0))
            samples_cpu.append(ncm_cpu + py_cpu)
            samples_rss.append(ncm_rss + py_rss)
            ncm_rss_list.append(ncm_rss)
            py_rss_list.append(py_rss)
            time.sleep(1.0)

        print(f"cold_start_s={cold_start_s:.3f}")
        print(f"render_uncached_ms={render_uncached_ms:.2f}")
        print(f"render_cached_ms={render_cached_ms:.2f}")
        print(f"idle_cpu_avg_pct={sum(samples_cpu)/len(samples_cpu):.2f}")
        print(f"idle_rss_avg_mb={sum(samples_rss)/len(samples_rss):.2f}")
        print(f"idle_ncm_rss_mb={sum(ncm_rss_list)/len(ncm_rss_list):.2f}")
        print(f"idle_python_rss_mb={sum(py_rss_list)/len(py_rss_list):.2f}")
    finally:
        terminate_proc(bridge_proc)
        terminate_proc(ncm_proc)
        shutil.rmtree(isolated_home, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
