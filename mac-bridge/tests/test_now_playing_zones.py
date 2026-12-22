"""Firmware tap zones (core/now_playing_hit.h) must match the rendered now-playing layout."""
import re
from pathlib import Path

import pytest

from papercrate.epd_renderer import DEFAULT_PROFILE, NOW_PLAYING_LAYOUT, PICO_PROFILE

REPO = Path(__file__).resolve().parents[2]
HEADERS = {
    DEFAULT_PROFILE: REPO / "firmware/devices/reterminal-sticky/targets/examples/epd_hello/main/core/now_playing_hit.h",
    PICO_PROFILE: REPO / "firmware-read-pico/devices/read-pico/targets/examples/epd_hello/main/core/now_playing_hit.h",
}


def _defines(path: Path) -> dict[str, int]:
    return {m[1]: int(m[2]) for m in re.finditer(r"^#define\s+(NP_\w+)\s+(\d+)", path.read_text(), re.M)}


@pytest.mark.parametrize("profile_id", [DEFAULT_PROFILE, PICO_PROFILE])
def test_firmware_tap_zones_match_renderer_layout(profile_id: str):
    lay = NOW_PLAYING_LAYOUT[profile_id]
    assert _defines(HEADERS[profile_id]) == {
        "NP_CANVAS_W": lay.w,
        "NP_CANVAS_H": lay.h,
        "NP_LIST_TOP": lay.list_top,
        "NP_ROW_H": lay.row_h,
        "NP_ROWS": lay.rows,
        "NP_TAP_CTRL_TOP": lay.tap_ctrl_top,
    }
