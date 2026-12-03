#!/usr/bin/env python3
"""M0 PoC #1: Inspect macOS Now Playing metadata & playback control via media-control."""

import argparse
import base64
import json
import subprocess
import sys
import time
from pathlib import Path


def get_now_playing() -> dict | None:
    proc = subprocess.run(
        ["media-control", "get"],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"media-control get failed ({proc.returncode}): {proc.stderr.strip()}")
    raw = proc.stdout.strip()
    if not raw or raw == "null":
        return None
    return json.loads(raw)


def send_command(cmd: str) -> None:
    proc = subprocess.run(
        ["media-control", cmd],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"media-control {cmd} failed ({proc.returncode}): {proc.stderr.strip()}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Test media-control on macOS")
    parser.add_argument("--save-artwork", type=Path, help="Optional path to save decoded artworkData")
    parser.add_argument("--test-playback", action="store_true", help="Test play/pause and restore state")
    args = parser.parse_args()

    try:
        info = get_now_playing()
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    if info is None:
        print("Now Playing: <null> (no active media session reported by macOS MediaRemote)")
        return 0

    summary = {k: v for k, v in info.items() if k != "artworkData"}
    artwork_b64 = info.get("artworkData")
    summary["artworkData_bytes"] = len(base64.b64decode(artwork_b64)) if artwork_b64 else 0
    print(json.dumps(summary, ensure_ascii=False, indent=2))

    if artwork_b64 and args.save_artwork:
        args.save_artwork.parent.mkdir(parents=True, exist_ok=True)
        args.save_artwork.write_bytes(base64.b64decode(artwork_b64))
        print(f"Saved artwork to {args.save_artwork}")

    if args.test_playback:
        was_playing = bool(info.get("playing"))
        print(f"Testing playback control (initial playing={was_playing})...")
        if was_playing:
            send_command("pause")
            time.sleep(1.5)
            after_pause = get_now_playing()
            print(f"After pause -> playing={after_pause.get('playing') if after_pause else None}")
            send_command("play")
            time.sleep(1.5)
            after_play = get_now_playing()
            print(f"After play  -> playing={after_play.get('playing') if after_play else None}")
        else:
            send_command("play")
            time.sleep(1.5)
            after_play = get_now_playing()
            print(f"After play  -> playing={after_play.get('playing') if after_play else None}")
            send_command("pause")
            time.sleep(1.5)
            after_pause = get_now_playing()
            print(f"After pause -> playing={after_pause.get('playing') if after_pause else None}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
