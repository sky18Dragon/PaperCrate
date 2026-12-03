from __future__ import annotations

import hashlib
import io
import threading
from collections import OrderedDict
from dataclasses import dataclass
from datetime import datetime, timedelta, timezone
from pathlib import Path
from PIL import Image, ImageDraw, ImageEnhance, ImageFont, ImageOps

from .config import FONTS_DIR

BSP_W = 480
BSP_H = 800
MONO_BYTES = (BSP_W // 8) * BSP_H   # 48000
GRAY4_BYTES = (BSP_W // 4) * BSP_H  # 96000

DEFAULT_PROFILE = "reterminal-sticky-v1"
PICO_PROFILE = "read-pico-v1"
PICO_WIRE_W = 1216
PICO_WIRE_H = 684
PICO_MONO_STRIDE = PICO_WIRE_W // 8      # 152
PICO_MONO_BYTES = PICO_MONO_STRIDE * PICO_WIRE_H  # 103968
PICO_GRAY16_STRIDE = PICO_WIRE_W // 2    # 608
PICO_GRAY16_BYTES = PICO_GRAY16_STRIDE * PICO_WIRE_H  # 415872

_TZ_CST = timezone(timedelta(hours=8))

BOLD_FONT_CANDIDATES: tuple[tuple[str, int], ...] = (
    ("/System/Library/Fonts/Hiragino Sans GB.ttc", 2),
    ("/System/Library/Fonts/STHeiti Medium.ttc", 1),
    ("/System/Library/Fonts/STHeiti Medium.ttc", 0),
    ("/System/Library/Fonts/Hiragino Sans GB.ttc", 0),
    ("/System/Library/Fonts/PingFang.ttc", 0),
    ("/System/Library/Fonts/Supplemental/Songti.ttc", 0),
)

REGULAR_FONT_CANDIDATES: tuple[tuple[str, int], ...] = (
    ("/System/Library/Fonts/STHeiti Medium.ttc", 1),
    ("/System/Library/Fonts/Hiragino Sans GB.ttc", 2),
    ("/System/Library/Fonts/STHeiti Medium.ttc", 0),
    ("/System/Library/Fonts/Hiragino Sans GB.ttc", 0),
    ("/System/Library/Fonts/PingFang.ttc", 0),
    ("/System/Library/Fonts/Supplemental/Songti.ttc", 0),
)

MONO_FONT_PATH = "/System/Library/Fonts/Menlo.ttc"

_FRAME_CACHE_LOCK = threading.Lock()
_FRAME_CACHE: OrderedDict[str, bytes] = OrderedDict()
_FRAME_CACHE_MAX = 32


@dataclass(frozen=True)
class DisplayProfile:
    profile_id: str
    label: str
    wire_width: int
    wire_height: int
    portrait_size: tuple[int, int]
    landscape_size: tuple[int, int]
    formats: tuple[str, ...]
    default_fmt: str
    frame_bytes: dict[str, int]
    strides: dict[str, int]
    bpp: dict[str, int]
    packing_version: str

    def to_capability_dict(self) -> dict[str, object]:
        return {
            "label": self.label,
            "wire_size": [self.wire_width, self.wire_height],
            "logical_sizes": {
                "portrait": list(self.portrait_size),
                "landscape": list(self.landscape_size),
            },
            "formats": {
                fmt: {
                    "bytes": self.frame_bytes[fmt],
                    "stride": self.strides[fmt],
                    "bpp": self.bpp[fmt],
                }
                for fmt in self.formats
            },
            "default_fmt": self.default_fmt,
            "packing_version": self.packing_version,
        }


DISPLAY_PROFILES: dict[str, DisplayProfile] = {
    DEFAULT_PROFILE: DisplayProfile(
        profile_id=DEFAULT_PROFILE,
        label='Seeed reTerminal Sticky 3.97"',
        wire_width=BSP_W,
        wire_height=BSP_H,
        portrait_size=(BSP_W, BSP_H),
        landscape_size=(BSP_H, BSP_W),
        formats=("mono", "gray4"),
        default_fmt="gray4",
        frame_bytes={"mono": MONO_BYTES, "gray4": GRAY4_BYTES},
        strides={"mono": BSP_W // 8, "gray4": BSP_W // 4},
        bpp={"mono": 1, "gray4": 2},
        packing_version="sticky-v1",
    ),
    PICO_PROFILE: DisplayProfile(
        profile_id=PICO_PROFILE,
        label='MindReset Read Pico 4.7"',
        wire_width=PICO_WIRE_W,
        wire_height=PICO_WIRE_H,
        portrait_size=(PICO_WIRE_H, PICO_WIRE_W),
        landscape_size=(PICO_WIRE_W, PICO_WIRE_H),
        formats=("mono", "gray16"),
        default_fmt="gray16",
        frame_bytes={"mono": PICO_MONO_BYTES, "gray16": PICO_GRAY16_BYTES},
        strides={"mono": PICO_MONO_STRIDE, "gray16": PICO_GRAY16_STRIDE},
        bpp={"mono": 1, "gray16": 4},
        packing_version="pico-v1",
    ),
}


def get_display_profile(profile_id: str) -> DisplayProfile:
    prof = DISPLAY_PROFILES.get(profile_id)
    if prof is None:
        raise ValueError(f"Unsupported display profile: {profile_id}")
    return prof


def validate_profile_format(profile_id: str, fmt: str) -> DisplayProfile:
    prof = get_display_profile(profile_id)
    if fmt not in prof.formats:
        raise ValueError(f"Format '{fmt}' is not supported by profile '{profile_id}'")
    return prof


def _make_gray4_palette() -> Image.Image:
    pal = Image.new("P", (1, 1))
    entries = [0, 0, 0, 85, 85, 85, 170, 170, 170, 255, 255, 255] * 64
    pal.putpalette(entries[:768])
    return pal


def _make_gray16_palette() -> Image.Image:
    pal = Image.new("P", (1, 1))
    entries: list[int] = []
    for level in range(16):
        v = level * 17
        entries.extend((v, v, v))
    pal.putpalette((entries * 16)[:768])
    return pal


_GRAY4_PALETTE = _make_gray4_palette()
_GRAY16_PALETTE = _make_gray16_palette()


def _bundled_font_candidates(bold: bool, mono: bool = False) -> list[tuple[str, int]]:
    if FONTS_DIR is None or not FONTS_DIR.exists():
        return []
    if mono:
        names = ["Menlo.ttc", "JetBrainsMono-Bold.ttf", "JetBrainsMono-Regular.ttf"]
        return [(str(FONTS_DIR / n), 0) for n in names if (FONTS_DIR / n).exists()]
    names = [
        ("Hiragino Sans GB.ttc", 2 if bold else 0),
        ("STHeiti Medium.ttc", 1 if bold else 0),
        ("NotoSansCJKsc-Bold.otf" if bold else "NotoSansCJKsc-Regular.otf", 0),
    ]
    return [(str(FONTS_DIR / n), idx) for n, idx in names if (FONTS_DIR / n).exists()]


def _load_font(size: int, bold: bool = False) -> ImageFont.ImageFont | ImageFont.FreeTypeFont:
    candidates = [*_bundled_font_candidates(bold=bold, mono=False), *(BOLD_FONT_CANDIDATES if bold else REGULAR_FONT_CANDIDATES)]
    for path_str, index in candidates:
        if Path(path_str).exists():
            try:
                return ImageFont.truetype(path_str, size=size, index=index)
            except OSError:
                continue
    return ImageFont.load_default()


def _load_mono_font(size: int, bold: bool = False) -> ImageFont.ImageFont | ImageFont.FreeTypeFont:
    for path_str, index in _bundled_font_candidates(bold=bold, mono=True):
        try:
            return ImageFont.truetype(path_str, size=size, index=index)
        except OSError:
            continue
    if Path(MONO_FONT_PATH).exists():
        try:
            return ImageFont.truetype(MONO_FONT_PATH, size=size, index=1 if bold else 0)
        except OSError:
            pass
    return _load_font(size, bold=bold)


def _truncate_text(draw: ImageDraw.ImageDraw, text: str, font: ImageFont.ImageFont | ImageFont.FreeTypeFont, max_w: int) -> str:
    if not text:
        return ""
    if draw.textlength(text, font=font) <= max_w:
        return text
    trimmed = text.rstrip()
    while len(trimmed) > 1 and draw.textlength(trimmed + "…", font=font) > max_w:
        trimmed = trimmed[:-1]
    return trimmed.rstrip() + "…"


def _wrap_title(
    draw: ImageDraw.ImageDraw,
    text: str,
    max_w: int,
    size_large: int,
    size_small: int,
    max_lines: int = 2,
) -> tuple[list[str], ImageFont.ImageFont | ImageFont.FreeTypeFont]:
    f_large = _load_font(size_large, bold=True)
    if not text or draw.textlength(text, font=f_large) <= max_w:
        return [text or ""], f_large

    f_small = _load_font(size_small, bold=True)
    if draw.textlength(text, font=f_small) <= max_w:
        return [text], f_small

    lines: list[str] = []
    remaining = text.strip()
    for line_idx in range(max_lines):
        if not remaining:
            break
        if line_idx == max_lines - 1:
            lines.append(_truncate_text(draw, remaining, f_small, max_w))
            break
        fit = len(remaining)
        while fit > 1 and draw.textlength(remaining[:fit], font=f_small) > max_w:
            fit -= 1
        if fit < len(remaining):
            space_pos = remaining.rfind(" ", 0, fit + 1)
            if space_pos > 2:
                fit = space_pos
        lines.append(remaining[:fit].rstrip())
        remaining = remaining[fit:].lstrip()
    return lines or [""], f_small


def _draw_text_centered_y(
    draw: ImageDraw.ImageDraw,
    x: int,
    box_top: int,
    box_h: int,
    text: str,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    fill: int,
) -> None:
    bbox = draw.textbbox((0, 0), text, font=font)
    text_h = bbox[3] - bbox[1]
    y = box_top + (box_h - text_h) // 2 - bbox[1]
    draw.text((x, y), text, fill=fill, font=font)


def _draw_text_right(
    draw: ImageDraw.ImageDraw,
    right_x: int,
    y: int,
    text: str,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    fill: int,
) -> None:
    w = int(round(draw.textlength(text, font=font)))
    draw.text((right_x - w, y), text, fill=fill, font=font)


def _format_publish_time(publish_time_ms: int) -> tuple[str, str]:
    if not publish_time_ms or publish_time_ms <= 0:
        return "", ""
    try:
        dt = datetime.fromtimestamp(publish_time_ms / 1000.0, tz=_TZ_CST)
        return f"{dt.year}.{dt.month:02d}", f"{dt.year}年{dt.month}月"
    except Exception:
        return "", ""


def _quantize_gray4_l(img: Image.Image) -> Image.Image:
    lut = [min(3, (v * 4) // 256) * 85 for v in range(256)]
    return img.point(lut, mode="L")


def _quantize_gray16_l(img: Image.Image) -> Image.Image:
    lut = [(v >> 4) * 17 for v in range(256)]
    return img.point(lut, mode="L")


def orient_to_bsp(img: Image.Image, orient: str) -> Image.Image:
    """Map logical landscape (800x480) or portrait (480x800) to bsp_epd 480x800.

    Verified hardware mapping:
    - portrait:  bsp_x = px, bsp_y = py
    - landscape: bsp_x = 479 - ly, bsp_y = lx  (Pillow ROTATE_270)
    """
    if orient == "landscape":
        if img.size != (800, 480):
            raise ValueError(f"Expected 800x480 for landscape, got {img.size}")
        return img.transpose(Image.Transpose.ROTATE_270)
    if orient == "portrait":
        if img.size != (480, 800):
            raise ValueError(f"Expected 480x800 for portrait, got {img.size}")
        return img
    raise ValueError(f"Unsupported orient: {orient}")


def orient_to_wire(img: Image.Image, orient: str, profile: str = DEFAULT_PROFILE) -> Image.Image:
    """Map logical landscape/portrait image to the device profile's native wire orientation.

    For `reterminal-sticky-v1`, delegates to `orient_to_bsp` (480x800).
    For `read-pico-v1` (native 1216x684):
    - landscape (1216x684): identity (wire_x = lx, wire_y = ly)
    - portrait (684x1216):  matches epdiy EPD_ROT_INVERTED_PORTRAIT
      (wire_x = py, wire_y = 683 - px -> Pillow ROTATE_90)
    """
    prof = get_display_profile(profile)
    if prof.profile_id == DEFAULT_PROFILE:
        return orient_to_bsp(img, orient)

    if orient == "landscape":
        if img.size != prof.landscape_size:
            raise ValueError(f"Expected {prof.landscape_size} for landscape, got {img.size}")
        return img
    if orient == "portrait":
        if img.size != prof.portrait_size:
            raise ValueError(f"Expected {prof.portrait_size} for portrait, got {img.size}")
        return img.transpose(Image.Transpose.ROTATE_90)
    raise ValueError(f"Unsupported orient: {orient}")


def pack_mono_wire(wire_img_l: Image.Image, profile: str = DEFAULT_PROFILE) -> bytes:
    """Pack wire-oriented L-mode image to 1 bpp MSB-first (1=white, 0=black)."""
    prof = get_display_profile(profile)
    expected_size = (prof.wire_width, prof.wire_height)
    if wire_img_l.size != expected_size:
        raise ValueError(f"Expected {expected_size[0]}x{expected_size[1]}, got {wire_img_l.size}")
    if prof.wire_width % 8 != 0:
        raise ValueError(f"Wire width {prof.wire_width} must be byte-aligned")
    mono = wire_img_l.convert("1", dither=Image.Dither.NONE)
    data = mono.tobytes()
    expected_bytes = prof.frame_bytes["mono"]
    if len(data) != expected_bytes:
        raise RuntimeError(f"Unexpected mono payload size: {len(data)} != {expected_bytes}")
    return data


def pack_mono_48k(bsp_img_l: Image.Image) -> bytes:
    """Pack 480x800 L-mode image to 48000 bytes (1 bpp MSB first, 1=white, 0=black)."""
    return pack_mono_wire(bsp_img_l, profile=DEFAULT_PROFILE)


def pack_gray4_96k(bsp_img_l: Image.Image) -> bytes:
    """Pack 480x800 L-mode image to 96000 bytes (2 bpp MSB first, 0=black .. 3=white)."""
    if bsp_img_l.size != (BSP_W, BSP_H):
        raise ValueError(f"Expected {BSP_W}x{BSP_H}, got {bsp_img_l.size}")
    raw = bsp_img_l.convert("L").tobytes()
    levels = bytes(min(3, (b * 4) // 256) for b in raw)
    out = bytearray(GRAY4_BYTES)
    j = 0
    for i in range(0, len(levels), 4):
        out[j] = (levels[i] << 6) | (levels[i + 1] << 4) | (levels[i + 2] << 2) | levels[i + 3]
        j += 1
    return bytes(out)


def pack_gray16_pico(wire_img_l: Image.Image) -> bytes:
    """Pack 1216x684 wire-oriented L-mode image to 415872 bytes (4 bpp, 0=black..15=white).

    Matches MindReset/read_pico_firmware epdiy.c epd_draw_pixel / epd_copy_to_framebuffer:
    - even x (x % 2 == 0) in low nibble [3:0]
    - odd  x (x % 2 == 1) in high nibble [7:4]
    """
    if wire_img_l.size != (PICO_WIRE_W, PICO_WIRE_H):
        raise ValueError(f"Expected {PICO_WIRE_W}x{PICO_WIRE_H}, got {wire_img_l.size}")
    raw = wire_img_l.convert("L").tobytes()
    out = bytes((b1 & 0xF0) | (b0 >> 4) for b0, b1 in zip(raw[0::2], raw[1::2]))
    if len(out) != PICO_GRAY16_BYTES:
        raise RuntimeError(f"Unexpected gray16 payload size: {len(out)} != {PICO_GRAY16_BYTES}")
    return out


@dataclass
class RenderModel:
    shelf_label: str = ""
    mode_label: str = ""
    album_name: str = ""
    track_title: str = ""
    artist: str = ""
    playing: bool = False
    album_index: int = 0
    album_count: int = 1
    track_index: int = 0
    track_count: int = 0
    publish_time: int = 0
    battery_pct: int | None = None
    ext_power: bool = False
    cover_bytes: bytes | None = None


def _build_cover_tile(cover_bytes: bytes | None, size: int, fmt: str) -> Image.Image:
    if cover_bytes:
        try:
            src = Image.open(io.BytesIO(cover_bytes)).convert("L")
            sq = ImageOps.fit(src, (size, size), method=Image.Resampling.LANCZOS)
            sq = ImageOps.autocontrast(sq, cutoff=1)
            sq = ImageEnhance.Contrast(sq).enhance(1.22)
            sq = ImageEnhance.Sharpness(sq).enhance(1.35)
            if fmt == "mono":
                return sq.convert("1", dither=Image.Dither.FLOYDSTEINBERG).convert("L")
            if fmt == "gray16":
                q = sq.convert("RGB").quantize(palette=_GRAY16_PALETTE, dither=Image.Dither.FLOYDSTEINBERG).convert("L")
                return _quantize_gray16_l(q)
            q = sq.convert("RGB").quantize(palette=_GRAY4_PALETTE, dither=Image.Dither.FLOYDSTEINBERG).convert("L")
            return _quantize_gray4_l(q)
        except Exception:
            pass

    # Clean fallback vinyl sleeve placeholder
    tile = Image.new("L", (size, size), 255)
    d = ImageDraw.Draw(tile)
    bg_gray = 187 if fmt == "gray16" else (170 if fmt == "gray4" else 255)
    d.rectangle([0, 0, size - 1, size - 1], fill=bg_gray)
    cx, cy = size // 2, size // 2
    r_outer = int(size * 0.34)
    r_label = int(size * 0.13)
    r_hole = max(10, int(size * 0.032))
    d.ellipse([cx - r_outer, cy - r_outer, cx + r_outer, cy + r_outer], fill=0)
    d.ellipse([cx - r_label, cy - r_label, cx + r_label, cy + r_label], fill=bg_gray)
    d.ellipse([cx - r_hole, cy - r_hole, cx + r_hole, cy + r_hole], fill=255 if fmt != "mono" else 0)
    if fmt == "gray16":
        return _quantize_gray16_l(tile)
    if fmt == "gray4":
        return _quantize_gray4_l(tile)
    return tile.convert("1", dither=Image.Dither.NONE).convert("L")


def _draw_status_badge(
    draw: ImageDraw.ImageDraw,
    x: int,
    y: int,
    playing: bool,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    h: int = 30,
    pad_x: int = 12,
    icon_w: int = 12,
    gap: int = 7,
) -> int:
    label = "PLAYING" if playing else "PAUSED"
    text_w = int(round(draw.textlength(label, font=font)))
    w = pad_x + icon_w + gap + text_w + pad_x
    cy = y + h // 2
    ix = x + pad_x
    half_icon = max(6, h // 5)

    if playing:
        draw.rectangle([x, y, x + w - 1, y + h - 1], fill=0)
        draw.polygon([(ix + 1, cy - half_icon), (ix + 1, cy + half_icon), (ix + icon_w - 1, cy)], fill=255)
        _draw_text_centered_y(draw, ix + icon_w + gap, y, h, label, font, fill=255)
    else:
        draw.rectangle([x, y, x + w - 1, y + h - 1], fill=255, outline=0, width=2)
        bar_w = max(3, icon_w // 4)
        draw.rectangle([ix + 1, cy - half_icon, ix + 1 + bar_w, cy + half_icon], fill=0)
        draw.rectangle([ix + icon_w - 1 - bar_w, cy - half_icon, ix + icon_w - 1, cy + half_icon], fill=0)
        _draw_text_centered_y(draw, ix + icon_w + gap, y, h, label, font, fill=0)
    return w


def _measure_status_badge_width(
    draw: ImageDraw.ImageDraw,
    playing: bool,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    pad_x: int = 12,
    icon_w: int = 12,
    gap: int = 7,
) -> int:
    label = "PLAYING" if playing else "PAUSED"
    return pad_x + icon_w + gap + int(round(draw.textlength(label, font=font))) + pad_x


def _draw_battery_icon(
    draw: ImageDraw.ImageDraw,
    x: int,
    y: int,
    pct: int,
    ext_power: bool,
    fg: int = 255,
    bg: int = 0,
    scale: float = 1.0,
) -> int:
    bw = int(round(21 * scale))
    bh = int(round(11 * scale))
    tip_w = max(2, int(round(2 * scale)))
    stroke = max(2, int(round(2 * scale)))
    draw.rectangle([x, y, x + bw, y + bh], outline=fg, width=stroke)
    draw.rectangle([x + bw + 1, y + int(round(3 * scale)), x + bw + tip_w, y + bh - int(round(3 * scale))], fill=fg)
    pad = stroke + 1
    inner_max = max(4, bw - 2 * pad + 1)
    fill_w = max(2, int(round(inner_max * max(0, min(100, pct)) / 100.0)))
    draw.rectangle([x + pad, y + pad, x + pad + fill_w - 1, y + bh - pad], fill=fg)
    if ext_power:
        mid_x = x + bw // 2
        mid_y = y + bh // 2
        d = max(2, int(round(2 * scale)))
        draw.rectangle([mid_x - d, mid_y - d // 2, mid_x + d, mid_y + d // 2], fill=bg)
    return bw + tip_w + 1


def _draw_track_ticks(
    draw: ImageDraw.ImageDraw,
    x: int,
    y: int,
    w: int,
    index: int,
    count: int,
    track_gray: int,
    thick: int = 4,
) -> None:
    count = max(1, count)
    idx = index % count
    if count > 18:
        draw.rectangle([x, y + 1, x + w - 1, y + max(3, thick - 1)], fill=track_gray)
        seg_w = max(20, w // count)
        sx = x if count == 1 else x + int(round((w - seg_w) * (idx / (count - 1))))
        draw.rectangle([sx, y, sx + seg_w - 1, y + thick], fill=0)
        return

    gap = 4 if w < 400 else 6
    step = (w + gap) / count
    for i in range(count):
        sx0 = x + int(round(i * step))
        sx1 = (x + w - 1) if (i == count - 1) else (x + int(round((i + 1) * step)) - gap - 1)
        if i == idx:
            draw.rectangle([sx0, y - 2, sx1, y + thick - 1], fill=0)
        else:
            draw.rectangle([sx0, y, sx1, y + max(1, thick // 2 - 1)], fill=track_gray)


def _finalize_canvas(
    ui_layer: Image.Image,
    inv_layer: Image.Image,
    inv_rects: list[tuple[int, int, int, int]],
) -> Image.Image:
    canvas = ui_layer.point(lambda v: 0 if v < 165 else 255, mode="L")
    inv_sharp = inv_layer.point(lambda v: 255 if v > 105 else 0, mode="L")
    for x0, y0, x1, y1 in inv_rects:
        canvas.paste(inv_sharp.crop((x0, y0, x1, y1)), (x0, y0))
    return canvas


def _render_sticky_card_image(model: RenderModel, orient: str, fmt: str) -> Image.Image:
    w, h = (800, 480) if orient == "landscape" else (480, 800)
    light_gray = 170 if fmt == "gray4" else 0

    f_mono_b = _load_mono_font(15, bold=True)
    f_mono_top = _load_mono_font(15, bold=True)
    f_badge = _load_mono_font(14, bold=True)
    f_artist = _load_font(22, bold=False)
    f_meta = _load_font(16, bold=False)
    f_bar_cjk = _load_font(16, bold=True)

    # Layer 1: pure-black text & outlined shapes on white background (threshold v < 165 -> 0)
    ui_layer = Image.new("L", (w, h), 255)
    ui_draw = ImageDraw.Draw(ui_layer)

    # Layer 2: inverted white-on-black text & icons on black background (threshold v > 105 -> 255)
    inv_layer = Image.new("L", (w, h), 0)
    inv_draw = ImageDraw.Draw(inv_layer)
    inv_rects: list[tuple[int, int, int, int]] = []

    if orient == "landscape":
        cover_sz = 400
        cx, cy = 16, 16
        tx, tw = 456, 324
        rx = tx + tw  # 780

        if model.playing:
            bw = _measure_status_badge_width(inv_draw, True, f_badge)
            _draw_status_badge(inv_draw, tx, 20, True, f_badge, h=30)
            inv_rects.append((tx, 20, tx + bw, 50))
        else:
            _draw_status_badge(ui_draw, tx, 20, False, f_badge, h=30)

        if model.track_count > 0:
            trk_txt = f"{model.track_index + 1:02d} / {model.track_count:02d}"
            trk_w = int(round(ui_draw.textlength(trk_txt, font=f_mono_top)))
            _draw_text_centered_y(ui_draw, rx - trk_w, 20, 30, trk_txt, f_mono_top, fill=0)

        ui_draw.rectangle([tx, 62, rx - 1, 63], fill=0)

        title_src = model.track_title or model.album_name or "Ready"
        lines, f_title = _wrap_title(ui_draw, title_src, tw, size_large=40, size_small=26, max_lines=2)
        line_h = 48 if len(lines) == 1 and f_title.size >= 38 else 34
        artist_str = _truncate_text(ui_draw, model.artist, f_artist, tw)
        block_h = len(lines) * line_h + (36 if artist_str else 0)
        ty = 64 + max(16, (324 - block_h) // 2)

        for ln in lines:
            ui_draw.text((tx, ty), ln, fill=0, font=f_title)
            ty += line_h
        if artist_str:
            ui_draw.text((tx, ty + 8), artist_str, fill=0, font=f_artist)

        inv_draw.rectangle([0, 432, w - 1, h - 1], fill=0)
        _draw_text_centered_y(inv_draw, 20, 432, 48, "PAPERCRATE", f_mono_b, fill=255)
        if model.battery_pct is not None:
            pct_txt = f"{'USB ' if model.ext_power else ''}{model.battery_pct}%"
            pct_w = int(round(inv_draw.textlength(pct_txt, font=f_mono_b)))
            _draw_text_centered_y(inv_draw, rx - pct_w, 432, 48, pct_txt, f_mono_b, fill=255)
            _draw_battery_icon(inv_draw, rx - pct_w - 8 - 24, 450, model.battery_pct, model.ext_power, fg=255, bg=0)
        inv_rects.append((0, 432, w, h))
    else:
        cover_sz = 480
        cx, cy = 0, 0
        tx, tw = 24, 432
        rx = tx + tw  # 456

        shelf_idx_txt = f"NO. {model.album_index + 1:02d} / {max(1, model.album_count):02d}"
        ui_draw.text((tx, 497), shelf_idx_txt, fill=0, font=f_mono_b)

        ym_short, ym_zh = _format_publish_time(model.publish_time)
        if ym_short:
            _draw_text_right(ui_draw, rx, 497, ym_short, f_mono_b, fill=0)

        album_src = model.album_name or model.track_title or "PaperCrate"
        lines, f_album = _wrap_title(ui_draw, album_src, tw, size_large=34, size_small=24, max_lines=2)
        line_h = 42 if len(lines) == 1 and f_album.size >= 32 else 32
        ty = 556
        for ln in lines:
            ui_draw.text((tx, ty), ln, fill=0, font=f_album)
            ty += line_h

        artist_str = _truncate_text(ui_draw, model.artist, f_artist, tw)
        if artist_str:
            ui_draw.text((tx, ty + 8), artist_str, fill=0, font=f_artist)
            ty += 38

        meta_parts: list[str] = []
        if ym_zh:
            meta_parts.append(f"发行于 {ym_zh}")
        if model.track_count > 0:
            meta_parts.append(f"收录 {model.track_count} 首")
        if meta_parts:
            meta_str = _truncate_text(ui_draw, " · ".join(meta_parts), f_meta, tw)
            ui_draw.text((tx, ty + 10), meta_str, fill=0, font=f_meta)

        inv_draw.rectangle([0, 752, w - 1, h - 1], fill=0)
        _draw_text_centered_y(inv_draw, tx, 752, 48, "横置放入播放", f_bar_cjk, fill=255)
        if model.battery_pct is not None:
            pct_txt = f"{model.battery_pct}%"
            pct_w = int(round(inv_draw.textlength(pct_txt, font=f_mono_b)))
            _draw_text_centered_y(inv_draw, rx - pct_w, 752, 48, pct_txt, f_mono_b, fill=255)
            _draw_battery_icon(inv_draw, rx - pct_w - 8 - 24, 770, model.battery_pct, model.ext_power, fg=255, bg=0)
        inv_rects.append((0, 752, w, h))

    canvas = _finalize_canvas(ui_layer, inv_layer, inv_rects)
    draw = ImageDraw.Draw(canvas)
    cover = _build_cover_tile(model.cover_bytes, cover_sz, fmt)

    if orient == "landscape":
        draw.line([(436, 16), (436, 415)], fill=light_gray, width=1)
        if model.track_count > 0:
            draw.line([(tx, 388), (rx - 1, 388)], fill=light_gray, width=1)
            _draw_track_ticks(draw, tx, 404, tw, model.track_index, model.track_count, light_gray)
        canvas.paste(cover, (cx, cy))
        draw.rectangle([cx, cy, cx + cover_sz - 1, cy + cover_sz - 1], outline=0, width=1)
    else:
        draw.line([(tx, 528), (rx - 1, 528)], fill=light_gray, width=1)
        canvas.paste(cover, (cx, cy))
        draw.rectangle([0, 480, w - 1, 481], fill=0)

    return _quantize_gray4_l(canvas) if fmt == "gray4" else canvas.convert("1", dither=Image.Dither.NONE).convert("L")


def _render_pico_card_image(model: RenderModel, orient: str, fmt: str) -> Image.Image:
    """Render Swiss-grid card for Read Pico 4.7" (1216x684 landscape or 684x1216 portrait)."""
    w, h = (PICO_WIRE_W, PICO_WIRE_H) if orient == "landscape" else (PICO_WIRE_H, PICO_WIRE_W)
    light_gray = 170 if fmt == "gray16" else 0

    f_mono_b = _load_mono_font(22, bold=True)
    f_mono_top = _load_mono_font(22, bold=True)
    f_badge = _load_mono_font(20, bold=True)
    f_artist = _load_font(32, bold=False)
    f_meta = _load_font(24, bold=False)
    f_bar_cjk = _load_font(24, bold=True)

    ui_layer = Image.new("L", (w, h), 255)
    ui_draw = ImageDraw.Draw(ui_layer)

    inv_layer = Image.new("L", (w, h), 0)
    inv_draw = ImageDraw.Draw(inv_layer)
    inv_rects: list[tuple[int, int, int, int]] = []

    if orient == "landscape":
        # 1216 x 684 desktop player view: left 572x572 cover + right typography + 64px bottom bar
        cover_sz = 572
        cx, cy = 24, 24
        tx, tw = 648, 536
        rx = tx + tw  # 1184
        bar_top = 620

        badge_h = 44
        if model.playing:
            bw = _measure_status_badge_width(inv_draw, True, f_badge, pad_x=16, icon_w=16, gap=10)
            _draw_status_badge(inv_draw, tx, 28, True, f_badge, h=badge_h, pad_x=16, icon_w=16, gap=10)
            inv_rects.append((tx, 28, tx + bw, 28 + badge_h))
        else:
            _draw_status_badge(ui_draw, tx, 28, False, f_badge, h=badge_h, pad_x=16, icon_w=16, gap=10)

        if model.track_count > 0:
            trk_txt = f"{model.track_index + 1:02d} / {model.track_count:02d}"
            trk_w = int(round(ui_draw.textlength(trk_txt, font=f_mono_top)))
            _draw_text_centered_y(ui_draw, rx - trk_w, 28, badge_h, trk_txt, f_mono_top, fill=0)

        ui_draw.rectangle([tx, 88, rx - 1, 90], fill=0)

        title_src = model.track_title or model.album_name or "Ready"
        lines, f_title = _wrap_title(ui_draw, title_src, tw, size_large=56, size_small=38, max_lines=2)
        line_h = 68 if len(lines) == 1 and f_title.size >= 52 else 50
        artist_str = _truncate_text(ui_draw, model.artist, f_artist, tw)
        block_h = len(lines) * line_h + (52 if artist_str else 0)
        ty = 92 + max(24, (456 - block_h) // 2)

        for ln in lines:
            ui_draw.text((tx, ty), ln, fill=0, font=f_title)
            ty += line_h
        if artist_str:
            ui_draw.text((tx, ty + 14), artist_str, fill=0, font=f_artist)

        inv_draw.rectangle([0, bar_top, w - 1, h - 1], fill=0)
        _draw_text_centered_y(inv_draw, 24, bar_top, h - bar_top, "PAPERCRATE · READ PICO", f_mono_b, fill=255)
        if model.battery_pct is not None:
            pct_txt = f"{'USB ' if model.ext_power else ''}{model.battery_pct}%"
            pct_w = int(round(inv_draw.textlength(pct_txt, font=f_mono_b)))
            _draw_text_centered_y(inv_draw, rx - pct_w, bar_top, h - bar_top, pct_txt, f_mono_b, fill=255)
            _draw_battery_icon(
                inv_draw,
                rx - pct_w - 12 - 34,
                bar_top + 23,
                model.battery_pct,
                model.ext_power,
                fg=255,
                bg=0,
                scale=1.5,
            )
        inv_rects.append((0, bar_top, w, h))
    else:
        # 684 x 1216 portrait record sleeve view: top 684x684 cover + metadata + 64px bottom bar
        cover_sz = 684
        cx, cy = 0, 0
        tx, tw = 34, 616
        rx = tx + tw  # 650
        bar_top = 1152

        shelf_idx_txt = f"NO. {model.album_index + 1:02d} / {max(1, model.album_count):02d}"
        ui_draw.text((tx, 712), shelf_idx_txt, fill=0, font=f_mono_b)

        ym_short, ym_zh = _format_publish_time(model.publish_time)
        if ym_short:
            _draw_text_right(ui_draw, rx, 712, ym_short, f_mono_b, fill=0)

        album_src = model.album_name or model.track_title or "PaperCrate"
        lines, f_album = _wrap_title(ui_draw, album_src, tw, size_large=48, size_small=34, max_lines=2)
        line_h = 60 if len(lines) == 1 and f_album.size >= 44 else 46
        ty = 794
        for ln in lines:
            ui_draw.text((tx, ty), ln, fill=0, font=f_album)
            ty += line_h

        artist_str = _truncate_text(ui_draw, model.artist, f_artist, tw)
        if artist_str:
            ui_draw.text((tx, ty + 14), artist_str, fill=0, font=f_artist)
            ty += 56

        meta_parts: list[str] = []
        if ym_zh:
            meta_parts.append(f"发行于 {ym_zh}")
        if model.track_count > 0:
            meta_parts.append(f"收录 {model.track_count} 首")
        if meta_parts:
            meta_str = _truncate_text(ui_draw, " · ".join(meta_parts), f_meta, tw)
            ui_draw.text((tx, ty + 16), meta_str, fill=0, font=f_meta)

        inv_draw.rectangle([0, bar_top, w - 1, h - 1], fill=0)
        _draw_text_centered_y(inv_draw, tx, bar_top, h - bar_top, "横置放入播放", f_bar_cjk, fill=255)
        if model.battery_pct is not None:
            pct_txt = f"{'USB ' if model.ext_power else ''}{model.battery_pct}%"
            pct_w = int(round(inv_draw.textlength(pct_txt, font=f_mono_b)))
            _draw_text_centered_y(inv_draw, rx - pct_w, bar_top, h - bar_top, pct_txt, f_mono_b, fill=255)
            _draw_battery_icon(
                inv_draw,
                rx - pct_w - 12 - 34,
                bar_top + 23,
                model.battery_pct,
                model.ext_power,
                fg=255,
                bg=0,
                scale=1.5,
            )
        inv_rects.append((0, bar_top, w, h))

    canvas = _finalize_canvas(ui_layer, inv_layer, inv_rects)
    draw = ImageDraw.Draw(canvas)
    cover = _build_cover_tile(model.cover_bytes, cover_sz, fmt)

    if orient == "landscape":
        draw.line([(620, 24), (620, 596)], fill=light_gray, width=2)
        if model.track_count > 0:
            draw.line([(tx, 558), (rx - 1, 558)], fill=light_gray, width=2)
            _draw_track_ticks(draw, tx, 580, tw, model.track_index, model.track_count, light_gray, thick=6)
        canvas.paste(cover, (cx, cy))
        draw.rectangle([cx, cy, cx + cover_sz - 1, cy + cover_sz - 1], outline=0, width=2)
    else:
        draw.line([(tx, 756), (rx - 1, 756)], fill=light_gray, width=2)
        canvas.paste(cover, (cx, cy))
        draw.rectangle([0, cover_sz, w - 1, cover_sz + 2], fill=0)

    return _quantize_gray16_l(canvas) if fmt == "gray16" else canvas.convert("1", dither=Image.Dither.NONE).convert("L")


def render_card_image(
    model: RenderModel,
    orient: str,
    fmt: str,
    profile: str = DEFAULT_PROFILE,
) -> Image.Image:
    """Render card in requested orientation and format for the target display profile."""
    if orient not in ("landscape", "portrait"):
        raise ValueError(f"Unsupported orient: {orient}")
    prof = validate_profile_format(profile, fmt)
    if prof.profile_id == DEFAULT_PROFILE:
        return _render_sticky_card_image(model, orient=orient, fmt=fmt)
    return _render_pico_card_image(model, orient=orient, fmt=fmt)


def _model_cache_key(
    model: RenderModel,
    orient: str,
    fmt: str,
    profile: str = DEFAULT_PROFILE,
) -> str:
    prof = validate_profile_format(profile, fmt)
    h = hashlib.sha1()
    for field in (
        prof.profile_id,
        prof.packing_version,
        orient,
        fmt,
        model.shelf_label,
        model.mode_label,
        model.album_name,
        model.track_title,
        model.artist,
        str(int(model.playing)),
        str(model.album_index),
        str(model.album_count),
        str(model.track_index),
        str(model.track_count),
        str(model.publish_time),
        str(model.battery_pct),
        str(int(model.ext_power)),
    ):
        h.update(field.encode("utf-8", errors="replace"))
        h.update(b"\x00")
    if model.cover_bytes:
        h.update(hashlib.sha1(model.cover_bytes).digest())
    return h.hexdigest()


def clear_render_cache() -> None:
    with _FRAME_CACHE_LOCK:
        _FRAME_CACHE.clear()


def render_bsp_payload(
    model: RenderModel,
    orient: str,
    fmt: str,
    profile: str = DEFAULT_PROFILE,
) -> bytes:
    prof = validate_profile_format(profile, fmt)
    key = _model_cache_key(model, orient, fmt, profile=prof.profile_id)
    with _FRAME_CACHE_LOCK:
        cached = _FRAME_CACHE.get(key)
        if cached is not None:
            _FRAME_CACHE.move_to_end(key)
            return cached

    img = render_card_image(model, orient=orient, fmt=fmt, profile=prof.profile_id)
    wire_img = orient_to_wire(img, orient=orient, profile=prof.profile_id)
    if prof.profile_id == DEFAULT_PROFILE:
        payload = pack_gray4_96k(wire_img) if fmt == "gray4" else pack_mono_48k(wire_img)
    else:
        payload = pack_gray16_pico(wire_img) if fmt == "gray16" else pack_mono_wire(wire_img, profile=prof.profile_id)

    with _FRAME_CACHE_LOCK:
        _FRAME_CACHE[key] = payload
        _FRAME_CACHE.move_to_end(key)
        while len(_FRAME_CACHE) > _FRAME_CACHE_MAX:
            _FRAME_CACHE.popitem(last=False)
    return payload
