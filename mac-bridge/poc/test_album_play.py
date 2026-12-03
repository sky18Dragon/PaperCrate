#!/usr/bin/env python3
"""M0 PoC #2: Test whether `orpheus://album/<id>` auto-plays an album on NetEaseMusic.app,
and check macOS Accessibility (AXUIElement / System Events) fallback visibility."""

import argparse
import json
import subprocess
import time


def media_get() -> dict | None:
    proc = subprocess.run(["media-control", "get"], capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        return {"error": proc.stderr.strip(), "returncode": proc.returncode}
    raw = proc.stdout.strip()
    if not raw or raw == "null":
        return None
    data = json.loads(raw)
    data.pop("artworkData", None)
    return data


def inspect_netease_ax() -> dict:
    script = '''
    tell application "System Events"
        if not (exists process "NeteaseMusic") then
            return "PROCESS_NOT_RUNNING"
        end if
        tell process "NeteaseMusic"
            set winCount to count of windows
            if winCount is 0 then
                return "NO_WINDOWS"
            end if
            set winTitle to name of front window
            try
                set btns to name of every button of front window
            on error errMsg
                set btns to "AX_ERR:" & errMsg
            end try
            return "WIN:" & winTitle & "|BTNS:" & (btns as string)
        end tell
    end tell
    '''
    proc = subprocess.run(["osascript", "-e", script], capture_output=True, text=True, check=False)
    return {
        "returncode": proc.returncode,
        "stdout": proc.stdout.strip(),
        "stderr": proc.stderr.strip(),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Test orpheus://album/<id> playback behavior")
    parser.add_argument("--album-id", default="18918", help="NetEase album ID to open (default: 18918)")
    parser.add_argument("--wait", type=float, default=3.5, help="Seconds to wait after open")
    args = parser.parse_args()

    before = media_get()
    print("=== BEFORE ===")
    print(json.dumps(before, ensure_ascii=False, indent=2))

    url = f"orpheus://album/{args.album_id}"
    print(f"\n=== OPENING {url} ===")
    open_proc = subprocess.run(["open", url], capture_output=True, text=True, check=False)
    print(f"open returncode={open_proc.returncode} stderr={open_proc.stderr.strip()}")

    time.sleep(args.wait)

    after = media_get()
    print("\n=== AFTER ===")
    print(json.dumps(after, ensure_ascii=False, indent=2))

    print("\n=== ACCESSIBILITY CHECK ===")
    ax = inspect_netease_ax()
    print(json.dumps(ax, ensure_ascii=False, indent=2))

    # Do not leave unsolicited music playing if it wasn't playing before
    was_playing = bool(before and before.get("playing"))
    now_playing = bool(after and after.get("playing"))
    if not was_playing and now_playing:
        print("\n=== RESTORING PAUSED STATE ===")
        subprocess.run(["media-control", "pause"], check=False)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
