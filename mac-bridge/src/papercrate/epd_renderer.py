from __future__ import annotations

import hashlib
import io
import math
import re
import threading
from collections import OrderedDict
from dataclasses import dataclass
from datetime import datetime, timedelta, timezone
from functools import lru_cache
from pathlib import Path
from PIL import Image, ImageChops, ImageDraw, ImageEnhance, ImageFilter, ImageFont, ImageOps

from .config import FONTS_DIR, normalize_language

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
_EN_MONTHS = ("Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec")
_CJK_NUM_RUN_RE = re.compile(r"([0-9]+(?:(?:\s*/\s*[0-9]+)|%)?)")
_CJK_REF_SAMPLE = "发行于年月收录首第张充电"
_NUM_REF_SAMPLE = "0123456789/%"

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


def _has_cjk(text: str) -> bool:
    return any(0x3400 <= ord(ch) <= 0x9FFF for ch in text)


@lru_cache(maxsize=32)
def _load_scaled_font_by_path(path: str, size: int, index: int) -> ImageFont.FreeTypeFont:
    return ImageFont.truetype(path, size=size, index=index)


def _load_digit_font(
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    scale: float = 0.88,
) -> ImageFont.ImageFont | ImageFont.FreeTypeFont:
    path = getattr(font, "path", None)
    size = getattr(font, "size", None)
    if path and size:
        scaled = max(10, int(round(size * scale)))
        if scaled != size:
            try:
                return _load_scaled_font_by_path(str(path), scaled, int(getattr(font, "index", 0) or 0))
            except OSError:
                pass
    return font


def _should_align_cjk_digits(text: str) -> bool:
    return bool(text) and _has_cjk(text) and any("0" <= ch <= "9" for ch in text)


def _measure_cjk_aligned_text(
    draw: ImageDraw.ImageDraw,
    text: str,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    digit_scale: float = 0.88,
) -> float:
    if not _should_align_cjk_digits(text):
        return float(draw.textlength(text, font=font))
    num_font = _load_digit_font(font, scale=digit_scale)
    total = 0.0
    for idx, seg in enumerate(_CJK_NUM_RUN_RE.split(text)):
        if not seg:
            continue
        f_seg = num_font if (idx % 2 == 1) else font
        total += float(draw.textlength(seg, font=f_seg))
    return total


def _truncate_cjk_aligned_text(
    draw: ImageDraw.ImageDraw,
    text: str,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    max_w: int,
    digit_scale: float = 0.88,
) -> str:
    if not text:
        return ""
    if _measure_cjk_aligned_text(draw, text, font, digit_scale=digit_scale) <= max_w:
        return text
    trimmed = text.rstrip()
    while len(trimmed) > 1 and _measure_cjk_aligned_text(draw, trimmed + "…", font, digit_scale=digit_scale) > max_w:
        trimmed = trimmed[:-1]
    return trimmed.rstrip() + "…"


def _draw_cjk_aligned_text(
    draw: ImageDraw.ImageDraw,
    x: int,
    y: int,
    text: str,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    fill: int,
    digit_scale: float = 0.88,
) -> None:
    if not _should_align_cjk_digits(text):
        draw.text((x, y), text, fill=fill, font=font)
        return
    num_font = _load_digit_font(font, scale=digit_scale)
    zh_bbox = draw.textbbox((0, 0), _CJK_REF_SAMPLE, font=font)
    num_bbox = draw.textbbox((0, 0), _NUM_REF_SAMPLE, font=num_font)
    zh_mid = (zh_bbox[1] + zh_bbox[3]) / 2.0
    num_mid = (num_bbox[1] + num_bbox[3]) / 2.0
    dy = int(round(zh_mid - num_mid))

    cur_x = float(x)
    for idx, seg in enumerate(_CJK_NUM_RUN_RE.split(text)):
        if not seg:
            continue
        if idx % 2 == 1:
            draw.text((int(round(cur_x)), y + dy), seg, fill=fill, font=num_font)
            cur_x += float(draw.textlength(seg, font=num_font))
        else:
            draw.text((int(round(cur_x)), y), seg, fill=fill, font=font)
            cur_x += float(draw.textlength(seg, font=font))


def _draw_cjk_aligned_centered_y(
    draw: ImageDraw.ImageDraw,
    x: int,
    box_top: int,
    box_h: int,
    text: str,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    fill: int,
    digit_scale: float = 0.88,
) -> None:
    if not _should_align_cjk_digits(text):
        _draw_text_centered_y(draw, x, box_top, box_h, text, font, fill=fill)
        return
    zh_bbox = draw.textbbox((0, 0), _CJK_REF_SAMPLE, font=font)
    text_h = zh_bbox[3] - zh_bbox[1]
    y = box_top + (box_h - text_h) // 2 - zh_bbox[1]
    _draw_cjk_aligned_text(draw, x, y, text, font, fill=fill, digit_scale=digit_scale)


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


def _format_publish_time(publish_time_ms: int, language: str = "zh") -> tuple[str, str]:
    if not publish_time_ms or publish_time_ms <= 0:
        return "", ""
    try:
        dt = datetime.fromtimestamp(publish_time_ms / 1000.0, tz=_TZ_CST)
        lang = normalize_language(language)
        if lang == "en":
            return f"{dt.year}.{dt.month:02d}", f"{_EN_MONTHS[dt.month - 1]} {dt.year}"
        return f"{dt.year}.{dt.month:02d}", f"{dt.year} 年 {dt.month} 月"
    except Exception:
        return "", ""


def _lumi_gray8_to_gray4_level(v: int) -> int:
    """Lumi 0.194.0-beta.5 8-bit to 4-bit quantizer with deep-black crush."""
    q = (v * 15 + 127) // 255
    if q == 1 and v <= 13:
        q = 0
    return q


_PICO_GRAY8_TO_LEVEL: tuple[int, ...] = tuple(_lumi_gray8_to_gray4_level(v) for v in range(256))
_PICO_GRAY8_TO_L16: list[int] = [q * 17 for q in _PICO_GRAY8_TO_LEVEL]
_PICO_COVER_GAMMA_LUT: list[int] = [
    0 if v == 0 else (255 if v == 255 else int(round(255.0 * ((v / 255.0) ** 0.88))))
    for v in range(256)
]
_PICO_UI_WHITE_BG_LUT: list[int] = [
    0 if v <= 64 else (255 if v >= 224 else _PICO_GRAY8_TO_L16[int(round((v - 64) * 255.0 / 160.0))])
    for v in range(256)
]
_PICO_UI_BLACK_BG_LUT: list[int] = [
    0 if v <= 48 else (255 if v >= 176 else _PICO_GRAY8_TO_L16[int(round((v - 48) * 255.0 / 128.0))])
    for v in range(256)
]


def _quantize_gray4_l(img: Image.Image) -> Image.Image:
    lut = [min(3, (v * 4) // 256) * 85 for v in range(256)]
    return img.point(lut, mode="L")


def _quantize_gray16_l(img: Image.Image) -> Image.Image:
    return img.point(_PICO_GRAY8_TO_L16, mode="L")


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
    lvl = _PICO_GRAY8_TO_LEVEL
    out = bytes((lvl[b1] << 4) | lvl[b0] for b0, b1 in zip(raw[0::2], raw[1::2]))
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
    language: str = "zh"
    prev_covers: tuple[bytes | None, ...] = ()
    next_covers: tuple[bytes | None, ...] = ()


def _build_cover_tile(
    cover_bytes: bytes | None,
    size: int,
    fmt: str,
    acrylic_sheen: bool = False,
) -> Image.Image:
    if cover_bytes:
        try:
            src = Image.open(io.BytesIO(cover_bytes)).convert("L")
            sq = ImageOps.fit(src, (size, size), method=Image.Resampling.LANCZOS)
            sq = ImageOps.autocontrast(sq, cutoff=1)
            if fmt == "gray16":
                sq = ImageEnhance.Contrast(sq).enhance(1.10)
                sq = ImageEnhance.Sharpness(sq).enhance(1.20)
                sq = sq.point(_PICO_COVER_GAMMA_LUT, mode="L")
            else:
                sq = ImageEnhance.Contrast(sq).enhance(1.22)
                sq = ImageEnhance.Sharpness(sq).enhance(1.35)
            if acrylic_sheen and fmt != "mono":
                sq = ImageChops.add(sq, _build_acrylic_sheen_mask(size))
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


def _status_badge_label(playing: bool, language: str = "zh") -> str:
    if normalize_language(language) == "zh":
        return "播放中" if playing else "已暂停"
    return "PLAYING" if playing else "PAUSED"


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
    language: str = "zh",
) -> int:
    label = _status_badge_label(playing, language=language)
    text_w = int(round(draw.textlength(label, font=font)))
    w = pad_x + icon_w + gap + text_w + pad_x
    cy = y + h // 2
    ix = x + pad_x
    half_icon = max(6, h // 5)

    if playing:
        draw.rectangle([x, y, x + w - 1, y + h - 1], fill=0)
        bar_w = max(3, icon_w // 4)
        draw.rectangle([ix + 1, cy - half_icon, ix + 1 + bar_w, cy + half_icon], fill=255)
        draw.rectangle([ix + icon_w - 1 - bar_w, cy - half_icon, ix + icon_w - 1, cy + half_icon], fill=255)
        _draw_text_centered_y(draw, ix + icon_w + gap, y, h, label, font, fill=255)
    else:
        draw.rectangle([x, y, x + w - 1, y + h - 1], fill=255, outline=0, width=2)
        draw.polygon([(ix + 1, cy - half_icon), (ix + 1, cy + half_icon), (ix + icon_w - 1, cy)], fill=0)
        _draw_text_centered_y(draw, ix + icon_w + gap, y, h, label, font, fill=0)
    return w


def _measure_status_badge_width(
    draw: ImageDraw.ImageDraw,
    playing: bool,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    pad_x: int = 12,
    icon_w: int = 12,
    gap: int = 7,
    language: str = "zh",
) -> int:
    label = _status_badge_label(playing, language=language)
    return pad_x + icon_w + gap + int(round(draw.textlength(label, font=font))) + pad_x


def _draw_bottom_battery(
    draw: ImageDraw.ImageDraw,
    rx: int,
    bar_top: int,
    bar_h: int,
    pct: int,
    ext_power: bool,
    lang: str,
    f_mono_b: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    f_cjk_b: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    icon_y: int,
    icon_gap: int = 8,
    icon_scale: float = 1.0,
) -> None:
    icon_total_w = int(round(21 * icon_scale)) + max(2, int(round(2 * icon_scale))) + 1
    if lang == "zh" and ext_power:
        pct_txt = f"充电 {pct}%"
        pct_w = int(round(_measure_cjk_aligned_text(draw, pct_txt, f_cjk_b)))
        _draw_cjk_aligned_centered_y(draw, rx - pct_w, bar_top, bar_h, pct_txt, f_cjk_b, fill=255)
    else:
        pct_txt = f"{'USB ' if (lang == 'en' and ext_power) else ''}{pct}%"
        pct_w = int(round(draw.textlength(pct_txt, font=f_mono_b)))
        _draw_text_centered_y(draw, rx - pct_w, bar_top, bar_h, pct_txt, f_mono_b, fill=255)
    _draw_battery_icon(
        draw,
        rx - pct_w - icon_gap - icon_total_w,
        icon_y,
        pct,
        ext_power,
        fg=255,
        bg=0,
        scale=icon_scale,
    )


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


def _finalize_pico_gray16_canvas(
    ui_layer: Image.Image,
    inv_layer: Image.Image,
    inv_rects: list[tuple[int, int, int, int]],
) -> Image.Image:
    canvas = ui_layer.point(_PICO_UI_WHITE_BG_LUT, mode="L")
    inv_aa = inv_layer.point(_PICO_UI_BLACK_BG_LUT, mode="L")
    for x0, y0, x1, y1 in inv_rects:
        canvas.paste(inv_aa.crop((x0, y0, x1, y1)), (x0, y0))
    return canvas


_BAYER4: tuple[tuple[int, ...], ...] = (
    (0, 8, 2, 10),
    (12, 4, 14, 6),
    (3, 11, 1, 9),
    (15, 7, 13, 5),
)

@dataclass(frozen=True)
class _JewelCaseSpec:
    stage_w: int
    stage_h: int
    cx: int
    cy: int
    tray_w: int
    art_sz: int
    pad_tb: int
    pad_r: int
    ext_r: int
    ext_b: int
    rib_step: int
    hinge_h: int
    tab_w: int
    tab_h: int
    cast_gray: tuple[int, int, int, float]
    contact_gray: tuple[int, int, int, float]
    cast_mono: tuple[int, int, int, float]


_JEWELCASE_LAYOUT: dict[tuple[str, str], _JewelCaseSpec] = {
    (DEFAULT_PROFILE, "portrait"): _JewelCaseSpec(
        stage_w=480, stage_h=476, cx=44, cy=66, tray_w=35, art_sz=328,
        pad_tb=4, pad_r=5, ext_r=9, ext_b=8, rib_step=4, hinge_h=15, tab_w=16, tab_h=3,
        cast_gray=(12, 17, 10, 0.80), contact_gray=(4, 5, 3, 0.54), cast_mono=(10, 14, 6, 0.70),
    ),
    (DEFAULT_PROFILE, "landscape"): _JewelCaseSpec(
        stage_w=436, stage_h=432, cx=20, cy=46, tray_w=32, art_sz=312,
        pad_tb=4, pad_r=5, ext_r=9, ext_b=8, rib_step=4, hinge_h=15, tab_w=16, tab_h=3,
        cast_gray=(12, 16, 9, 0.80), contact_gray=(4, 5, 3, 0.54), cast_mono=(10, 13, 6, 0.70),
    ),
    (PICO_PROFILE, "portrait"): _JewelCaseSpec(
        stage_w=684, stage_h=682, cx=62, cy=96, tray_w=50, art_sz=468,
        pad_tb=6, pad_r=7, ext_r=13, ext_b=11, rib_step=6, hinge_h=22, tab_w=24, tab_h=5,
        cast_gray=(5, 7, 4, 0.62), contact_gray=(2, 3, 2, 0.55), cast_mono=(15, 20, 9, 0.70),
    ),
    (PICO_PROFILE, "landscape"): _JewelCaseSpec(
        stage_w=618, stage_h=620, cx=28, cy=66, tray_w=46, art_sz=446,
        pad_tb=6, pad_r=7, ext_r=12, ext_b=10, rib_step=6, hinge_h=22, tab_w=24, tab_h=5,
        cast_gray=(5, 6, 4, 0.62), contact_gray=(2, 3, 2, 0.55), cast_mono=(14, 19, 8, 0.70),
    ),
}


def _bayer4_quantize_stage(stage_l: Image.Image, fmt: str) -> Image.Image:
    """Ordered 4x4 Bayer quantization that keeps exact palette levels un-dithered."""
    w, h = stage_l.size
    src = stage_l.tobytes()
    out = bytearray(w * h)
    thresholds = [[((val + 0.5) / 16.0) - 0.5 for val in row] for row in _BAYER4]

    if fmt in ("gray4", "gray16"):
        step = 85.0 if fmt == "gray4" else 17.0
        max_lvl = 3 if fmt == "gray4" else 15
        step_int = int(step)
        for y in range(h):
            row_t = thresholds[y & 3]
            row_off = y * w
            for x in range(w):
                v = src[row_off + x]
                q = int((v + row_t[x & 3] * step) / step + 0.5)
                if q < 0:
                    q = 0
                elif q > max_lvl:
                    q = max_lvl
                out[row_off + x] = q * step_int
    else:
        for y in range(h):
            row_t = thresholds[y & 3]
            row_off = y * w
            for x in range(w):
                v = src[row_off + x]
                out[row_off + x] = 255 if (v + row_t[x & 3] * 255.0) >= 127.5 else 0

    return Image.frombytes("L", (w, h), bytes(out))


@lru_cache(maxsize=8)
def _build_acrylic_sheen_mask(art_sz: int) -> Image.Image:
    """Precompute diagonal glossy acrylic reflection band over the jewel case booklet."""
    buf = bytearray(art_sz * art_sz)
    for y in range(art_sz):
        row = y * art_sz
        for x in range(art_sz):
            d1 = (x * 0.68 + y * 0.73) / art_sz
            if 0.16 < d1 < 0.34:
                buf[row + x] = int(round(34.0 * math.sin(((d1 - 0.16) / 0.18) * math.pi)))
            elif 0.38 < d1 < 0.43:
                buf[row + x] = int(round(18.0 * math.sin(((d1 - 0.38) / 0.05) * math.pi)))
    return Image.frombytes("L", (art_sz, art_sz), bytes(buf))


def _build_jewelcase_cover_tile(cover_bytes: bytes | None, art_sz: int, fmt: str) -> Image.Image:
    # Omit diagonal acrylic sheen on Read Pico (gray16) where matte e-paper makes the highlight band look like shadow ghosting.
    return _build_cover_tile(cover_bytes, art_sz, fmt, acrylic_sheen=(fmt == "gray4"))


@lru_cache(maxsize=16)
def _build_jewelcase_stage(profile_id: str, orient: str, fmt: str) -> Image.Image:
    """Build and cache the 3D CD transparent acrylic jewel case stage and cast shadow."""
    spec = _JEWELCASE_LAYOUT[(profile_id, orient)]
    sw, sh = spec.stage_w, spec.stage_h
    cx, cy = spec.cx, spec.cy
    case_w = spec.tray_w + spec.art_sz + spec.pad_r
    case_h = spec.art_sz + spec.pad_tb * 2

    def _blur_case_mask(dx: int, dy: int, radius: int) -> bytes:
        m = Image.new("L", (sw, sh), 0)
        ImageDraw.Draw(m).polygon(
            [
                (cx + dx, cy + dy),
                (cx + case_w - 1 + dx, cy + dy),
                (cx + case_w - 1 + spec.ext_r + dx, cy + spec.ext_r // 2 + dy),
                (cx + case_w - 1 + spec.ext_r + dx, cy + case_h - 1 + spec.ext_b + dy),
                (cx + spec.ext_b // 2 + dx, cy + case_h - 1 + spec.ext_b + dy),
                (cx + dx, cy + case_h - 1 + dy),
            ],
            fill=255,
        )
        return m.filter(ImageFilter.GaussianBlur(radius=radius)).tobytes()

    if fmt == "gray16":
        c_dx, c_dy, c_blur, c_peak = spec.cast_gray
        k_dx, k_dy, k_blur, k_peak = spec.contact_gray
        cast_raw = _blur_case_mask(c_dx, c_dy, c_blur)
        contact_raw = _blur_case_mask(k_dx, k_dy, k_blur)
        shaded = bytes(
            255 if a < 0.14 else int(round(255.0 * (1.0 - min(0.82, a))))
            for c, k in zip(cast_raw, contact_raw)
            for a in (1.0 - (1.0 - (c / 255.0) * c_peak) * (1.0 - (k / 255.0) * k_peak),)
        )
    elif fmt == "gray4":
        c_dx, c_dy, c_blur, c_peak = spec.cast_gray
        k_dx, k_dy, k_blur, k_peak = spec.contact_gray
        cast_raw = _blur_case_mask(c_dx, c_dy, c_blur)
        contact_raw = _blur_case_mask(k_dx, k_dy, k_blur)
        shaded = bytes(
            int(round(255.0 * (1.0 - min(0.88, 1.0 - (1.0 - (c / 255.0) * c_peak) * (1.0 - (k / 255.0) * k_peak)))))
            for c, k in zip(cast_raw, contact_raw)
        )
    else:
        m_dx, m_dy, m_blur, m_peak = spec.cast_mono
        cast_raw = _blur_case_mask(m_dx, m_dy, m_blur)
        shaded = bytes(
            int(round(255.0 * (1.0 - (a if a >= 0.08 else 0.0))))
            for a in ((c / 255.0) * m_peak for c in cast_raw)
        )

    stage = _bayer4_quantize_stage(Image.frombytes("L", (sw, sh), shaded), fmt)
    draw = ImageDraw.Draw(stage)

    is_g16 = fmt == "gray16"
    is_g4 = fmt == "gray4"
    shell_fill = 238 if is_g16 else 255
    tray_fill = 187 if is_g16 else (170 if is_g4 else 255)
    rib_dark = 85 if (is_g16 or is_g4) else 0
    rib_light = 238 if is_g16 else 255
    rail_dark = 102 if is_g16 else (85 if is_g4 else 0)
    hinge_fill = 136 if is_g16 else (170 if is_g4 else 0)
    wall_outer = 68 if is_g16 else (85 if is_g4 else 0)
    wall_bright = 238 if is_g16 else 255
    wall_core = 51 if is_g16 else 0
    wall_mid = 153 if is_g16 else 170
    frame_outer = 85 if (is_g16 or is_g4) else 0
    recess_col = 119 if is_g16 else (85 if is_g4 else 0)

    # 1. Clear acrylic front body shell
    draw.rectangle([cx, cy, cx + case_w - 1, cy + case_h - 1], fill=shell_fill)

    # 2. Left translucent ribbed CD spine tray
    tray_x0 = cx + 2
    tray_x1 = cx + spec.tray_w - 3
    tray_y0 = cy + 3
    tray_y1 = cy + case_h - 4
    draw.rectangle([tray_x0, tray_y0, tray_x1, tray_y1], fill=tray_fill)

    rib_inset = 6 if is_g16 else 4
    rib_x0 = tray_x0 + rib_inset
    rib_x1 = tray_x1 - rib_inset
    for ry in range(tray_y0 + 6, tray_y1 - 6, spec.rib_step):
        draw.line([(rib_x0, ry), (rib_x1, ry)], fill=rib_dark, width=1)
        if ry + 1 < tray_y1 - 6:
            draw.line([(rib_x0, ry + 1), (rib_x1, ry + 1)], fill=rib_light, width=1)
        if spec.rib_step >= 6 and ry + 2 < tray_y1 - 6:
            draw.line([(rib_x0, ry + 2), (rib_x1, ry + 2)], fill=153 if is_g16 else 255, width=1)

    draw.line([(cx + 1, cy + 1), (cx + 1, cy + case_h - 2)], fill=255, width=1)
    draw.line([(tray_x0, tray_y0), (tray_x0, tray_y1)], fill=rail_dark, width=1)
    draw.line([(tray_x1 + 1, cy + 1), (tray_x1 + 1, cy + case_h - 2)], fill=recess_col, width=1)
    draw.line([(tray_x1 + 2, cy + 1), (tray_x1 + 2, cy + case_h - 2)], fill=255, width=1)
    for hy in (cy + int(case_h * 0.14), cy + int(case_h * 0.80)):
        draw.rectangle([tray_x1 - 2, hy, tray_x1 + 3, hy + spec.hinge_h], fill=hinge_fill, outline=255)

    # 3. 3D mitered extruded bottom & right translucent acrylic thickness walls
    bx0, by0 = cx, cy + case_h
    bx1 = cx + case_w - 1
    bx2 = cx + case_w - 1 + spec.ext_r
    bx3 = cx + spec.ext_b // 2
    for row in range(spec.ext_b):
        t = row / max(1, spec.ext_b - 1)
        x_l = int(round(bx0 + (bx3 - bx0) * t))
        x_r = int(round(bx1 + (bx2 - bx1) * t))
        y_r = by0 + row
        if row in (0, spec.ext_b - 1):
            col = wall_outer
        elif row in (1, spec.ext_b - 2):
            col = wall_bright
        elif row == spec.ext_b // 2:
            col = wall_core
        else:
            col = wall_mid
        draw.line([(x_l, y_r), (x_r, y_r)], fill=col, width=1)

    rx0, ry0 = cx + case_w, cy
    ry1 = cy + spec.ext_r // 2
    ry2 = cy + case_h + spec.ext_b - 1
    ry3 = cy + case_h
    for col_i in range(spec.ext_r):
        t = col_i / max(1, spec.ext_r - 1)
        y_top = int(round(ry0 + (ry1 - ry0) * t))
        y_bot = int(round(ry3 + (ry2 - ry3) * t))
        x_c = rx0 + col_i
        if col_i in (0, spec.ext_r - 1):
            col = wall_outer
        elif col_i in (1, spec.ext_r - 2):
            col = wall_bright
        elif col_i == spec.ext_r // 2:
            col = wall_core
        else:
            col = wall_mid
        draw.line([(x_c, y_top), (x_c, y_bot)], fill=col, width=1)

    # 4. Crisp outer acrylic edge & inner recessed booklet frame
    draw.line([(cx, cy), (cx + case_w - 1, cy)], fill=frame_outer, width=1)
    draw.line([(cx, cy), (cx, cy + case_h - 1)], fill=frame_outer, width=1)
    art_x = cx + spec.tray_w
    art_y = cy + spec.pad_tb
    draw.rectangle([art_x - 1, art_y - 1, art_x + spec.art_sz, art_y + spec.art_sz], outline=recess_col, width=1)
    return stage


def _cover_needs_inner_keyline(cover_bytes: bytes | None, size: int, fmt: str) -> bool:
    """Detect light/white-bordered covers that need a 1px inner keyline inside the acrylic lid."""
    if not cover_bytes:
        return fmt == "mono"
    try:
        src = Image.open(io.BytesIO(cover_bytes)).convert("L")
        sq = ImageOps.fit(src, (size, size), method=Image.Resampling.LANCZOS)
        sq = ImageOps.autocontrast(sq, cutoff=1)
        sq = ImageEnhance.Contrast(sq).enhance(1.22)
    except Exception:
        return fmt == "mono"

    px = sq.load()
    ring_t = min(3, size)
    light = 0
    total = 0
    for y in range(size):
        in_y_edge = y < ring_t or y >= size - ring_t
        for x in range(size):
            if in_y_edge or x < ring_t or x >= size - ring_t:
                total += 1
                if px[x, y] >= 195:
                    light += 1
    return total > 0 and (light / total) >= 0.22


def _paste_jewelcase_cover(
    canvas: Image.Image,
    model: RenderModel,
    profile_id: str,
    orient: str,
    fmt: str,
) -> None:
    """Composite the 3D CD acrylic jewel case stage, glossy booklet cover, and retaining tabs."""
    spec = _JEWELCASE_LAYOUT[(profile_id, orient)]
    stage = _build_jewelcase_stage(profile_id, orient, fmt)
    canvas.paste(stage, (0, 0))

    art_x = spec.cx + spec.tray_w
    art_y = spec.cy + spec.pad_tb
    cover = _build_jewelcase_cover_tile(model.cover_bytes, spec.art_sz, fmt)
    canvas.paste(cover, (art_x, art_y))

    draw = ImageDraw.Draw(canvas)
    tab_fill = 204 if fmt == "gray16" else (170 if fmt == "gray4" else 255)
    tab_outline = 102 if fmt == "gray16" else (85 if fmt == "gray4" else 0)
    for tx_tab in (art_x + int(spec.art_sz * 0.25), art_x + int(spec.art_sz * 0.72)):
        draw.rectangle(
            [tx_tab, art_y, tx_tab + spec.tab_w, art_y + spec.tab_h],
            fill=tab_fill,
            outline=tab_outline,
        )
        draw.rectangle(
            [tx_tab, art_y + spec.art_sz - 1 - spec.tab_h, tx_tab + spec.tab_w, art_y + spec.art_sz - 1],
            fill=tab_fill,
            outline=tab_outline,
        )

    if _cover_needs_inner_keyline(model.cover_bytes, spec.art_sz, fmt):
        keyline_col = 153 if fmt == "gray16" else (170 if fmt == "gray4" else 0)
        draw.rectangle([art_x, art_y, art_x + spec.art_sz - 1, art_y + spec.art_sz - 1], outline=keyline_col, width=1)


_COVERFLOW_STAGE_Y0 = 52
_COVERFLOW_STAGE_W = 480
_COVERFLOW_STAGE_H = 448


def _solve_linear_8x8(matrix: list[list[float]], rhs: list[float]) -> list[float]:
    n = 8
    aug = [row[:] + [rhs[i]] for i, row in enumerate(matrix)]
    for col in range(n):
        pivot = max(range(col, n), key=lambda r: abs(aug[r][col]))
        if abs(aug[pivot][col]) < 1e-12:
            raise ValueError("Singular perspective transform matrix")
        if pivot != col:
            aug[col], aug[pivot] = aug[pivot], aug[col]
        piv_val = aug[col][col]
        for j in range(col, n + 1):
            aug[col][j] /= piv_val
        for r in range(n):
            if r == col or aug[r][col] == 0.0:
                continue
            factor = aug[r][col]
            for j in range(col, n + 1):
                aug[r][j] -= factor * aug[col][j]
    return [aug[i][n] for i in range(n)]


def _find_perspective_coeffs(
    dst_pts: list[tuple[float, float]],
    src_pts: list[tuple[float, float]],
) -> tuple[float, ...]:
    """Compute Pillow PERSPECTIVE coefficients mapping output (x, y) to input (u, v)."""
    matrix: list[list[float]] = []
    rhs: list[float] = []
    for (x, y), (u, v) in zip(dst_pts, src_pts):
        matrix.append([x, y, 1.0, 0.0, 0.0, 0.0, -u * x, -u * y])
        rhs.append(u)
        matrix.append([0.0, 0.0, 0.0, x, y, 1.0, -v * x, -v * y])
        rhs.append(v)
    return tuple(_solve_linear_8x8(matrix, rhs))


def _prep_coverflow_art(cover_bytes: bytes | None, size: int, fmt: str) -> Image.Image:
    """Prepare 8-bit grayscale square cover artwork (or vinyl placeholder) for Cover Flow."""
    if cover_bytes:
        try:
            src = Image.open(io.BytesIO(cover_bytes)).convert("L")
            sq = ImageOps.fit(src, (size, size), method=Image.Resampling.LANCZOS)
            sq = ImageOps.autocontrast(sq, cutoff=1)
            sq = ImageEnhance.Contrast(sq).enhance(1.20)
            sq = ImageEnhance.Sharpness(sq).enhance(1.30)
            return sq
        except Exception:
            pass

    tile = Image.new("L", (size, size), 255)
    d = ImageDraw.Draw(tile)
    bg_gray = 175 if fmt == "gray4" else 220
    d.rectangle([0, 0, size - 1, size - 1], fill=bg_gray)
    cx, cy = size // 2, size // 2
    r_outer = int(size * 0.34)
    r_groove = int(size * 0.24)
    r_label = int(size * 0.13)
    r_hole = max(6, int(size * 0.032))
    d.ellipse([cx - r_outer, cy - r_outer, cx + r_outer, cy + r_outer], fill=0)
    d.ellipse([cx - r_groove, cy - r_groove, cx + r_groove, cy + r_groove], outline=85 if fmt == "gray4" else 140, width=1)
    d.ellipse([cx - r_label, cy - r_label, cx + r_label, cy + r_label], fill=bg_gray)
    d.ellipse([cx - r_hole, cy - r_hole, cx + r_hole, cy + r_hole], fill=255 if fmt != "mono" else 0)
    return tile


def _pad_edge_clamp(img: Image.Image, pad: int = 2) -> Image.Image:
    """Pad an L-mode image by clamping border pixels to prevent dark warp halos."""
    w, h = img.size
    out = Image.new("L", (w + 2 * pad, h + 2 * pad), 255)
    out.paste(img, (pad, pad))
    top_row = img.crop((0, 0, w, 1))
    bot_row = img.crop((0, h - 1, w, h))
    for i in range(pad):
        out.paste(top_row, (pad, i))
        out.paste(bot_row, (pad, pad + h + i))
    left_col = out.crop((pad, 0, pad + 1, h + 2 * pad))
    right_col = out.crop((pad + w - 1, 0, pad + w, h + 2 * pad))
    for i in range(pad):
        out.paste(left_col, (i, 0))
        out.paste(right_col, (pad + w + i, 0))
    return out


def _apply_horizontal_white_fade(img_l: Image.Image, left_fade: float, right_fade: float) -> Image.Image:
    """Linearly fade columns toward white (255) across width to convey 2.5D depth."""
    w, h = img_l.size
    if left_fade <= 0.0 and right_fade <= 0.0:
        return img_l
    ramp_bytes = bytes(
        int(round(255.0 * max(0.0, min(1.0, left_fade + (right_fade - left_fade) * (x / max(1, w - 1))))))
        for x in range(w)
    )
    mask = Image.frombytes("L", (w, 1), ramp_bytes).resize((w, h), Image.Resampling.NEAREST)
    white = Image.new("L", (w, h), 255)
    return Image.composite(white, img_l, mask)


def _make_reflection_strip(
    art_l: Image.Image,
    frac: float = 0.375,
    start_alpha: float = 0.44,
    power: float = 2.2,
) -> Image.Image:
    """Create a vertically mirrored floor reflection strip fading smoothly to white."""
    w, h = art_l.size
    ref_h = max(1, int(round(h * frac)))
    flipped = art_l.crop((0, h - ref_h, w, h)).transpose(Image.Transpose.FLIP_TOP_BOTTOM)
    alpha_col = bytes(
        int(round(255.0 * max(0.0, min(1.0, start_alpha * ((1.0 - (y / max(1, ref_h - 1))) ** power)))))
        for y in range(ref_h)
    )
    alpha_mask = Image.frombytes("L", (1, ref_h), alpha_col).resize((w, ref_h), Image.Resampling.NEAREST)
    white = Image.new("L", (w, ref_h), 255)
    return Image.composite(flipped, white, alpha_mask)


def _warp_quad_into_bbox(
    src_l: Image.Image,
    quad: list[tuple[float, float]],
    stage_size: tuple[int, int],
) -> tuple[Image.Image, Image.Image, tuple[int, int]] | None:
    """Perspective-warp src_l into quad within stage_size, returning (warped, mask, (bx0, by0))."""
    stage_w, stage_h = stage_size
    bx0 = max(0, int(math.floor(min(p[0] for p in quad))))
    by0 = max(0, int(math.floor(min(p[1] for p in quad))))
    bx1 = min(stage_w, int(math.ceil(max(p[0] for p in quad))))
    by1 = min(stage_h, int(math.ceil(max(p[1] for p in quad))))
    bw, bh = bx1 - bx0, by1 - by0
    if bw <= 0 or bh <= 0:
        return None

    pad = 2
    sw, sh = src_l.size
    padded = _pad_edge_clamp(src_l, pad=pad)
    local_quad = [(px - bx0, py - by0) for px, py in quad]
    src_pts = [
        (float(pad), float(pad)),
        (float(pad + sw), float(pad)),
        (float(pad + sw), float(pad + sh)),
        (float(pad), float(pad + sh)),
    ]
    coeffs = _find_perspective_coeffs(local_quad, src_pts)
    warped = padded.transform(
        (bw, bh),
        Image.Transform.PERSPECTIVE,
        coeffs,
        resample=Image.Resampling.BICUBIC,
        fillcolor=255,
    )

    mask_2x = Image.new("L", (bw * 2, bh * 2), 0)
    ImageDraw.Draw(mask_2x).polygon([(px * 2.0, py * 2.0) for px, py in local_quad], fill=255)
    mask = mask_2x.resize((bw, bh), Image.Resampling.BILINEAR)
    return warped, mask, (bx0, by0)


def _apply_overlap_cast_shadow(
    warped_l: Image.Image,
    bx0: int,
    shadow_edge_x: int,
    shadow_side: str,
    shadow_w: int = 12,
    min_factor: float = 0.58,
) -> Image.Image:
    """Darken the strip of a recessed wing adjacent to an overlapping foreground sleeve."""
    bw, bh = warped_l.size
    factors = [1.0] * bw
    has_shadow = False
    for lx in range(bw):
        sx = bx0 + lx
        if shadow_side == "right" and shadow_edge_x - shadow_w <= sx < shadow_edge_x:
            t = (sx - (shadow_edge_x - shadow_w)) / float(shadow_w)
            factors[lx] = 1.0 - (1.0 - min_factor) * (t ** 1.6)
            has_shadow = True
        elif shadow_side == "left" and shadow_edge_x <= sx < shadow_edge_x + shadow_w:
            t = 1.0 - (sx - shadow_edge_x) / float(shadow_w)
            factors[lx] = 1.0 - (1.0 - min_factor) * (t ** 1.6)
            has_shadow = True
    if not has_shadow:
        return warped_l

    alpha_row = bytes(int(round(255.0 * (1.0 - f))) for f in factors)
    mask = Image.frombytes("L", (bw, 1), alpha_row).resize((bw, bh), Image.Resampling.NEAREST)
    black = Image.new("L", (bw, bh), 0)
    return Image.composite(black, warped_l, mask)


def _quantize_cover_l(img_l: Image.Image, fmt: str) -> Image.Image:
    """Floyd-Steinberg quantize photographic cover artwork to target e-ink levels."""
    if fmt == "mono":
        return img_l.convert("1", dither=Image.Dither.FLOYDSTEINBERG).convert("L")
    if fmt == "gray16":
        q = img_l.convert("RGB").quantize(palette=_GRAY16_PALETTE, dither=Image.Dither.FLOYDSTEINBERG).convert("L")
        return _quantize_gray16_l(q)
    q = img_l.convert("RGB").quantize(palette=_GRAY4_PALETTE, dither=Image.Dither.FLOYDSTEINBERG).convert("L")
    return _quantize_gray4_l(q)


def _paste_sticky_coverflow_stage(
    canvas: Image.Image,
    model: RenderModel,
    fmt: str,
) -> None:
    """Composite the 2.5D iPod Classic Cover Flow bookshelf stage onto Sticky portrait canvas."""
    sw, sh = _COVERFLOW_STAGE_W, _COVERFLOW_STAGE_H
    backdrop_l = Image.new("L", (sw, sh), 255)

    # Wing slot specifications in stage-local coordinates (stage sits at y=52..500).
    wing_specs: list[tuple[bytes | None, dict[str, object]]] = []
    if len(model.prev_covers) >= 2:
        wing_specs.append((model.prev_covers[1], {
            "cover_quad": [(-36.0, 64.0), (50.0, 88.0), (50.0, 248.0), (-36.0, 272.0)],
            "refl_quad": [(-36.0, 275.0), (50.0, 251.0), (50.0, 309.0), (-36.0, 353.0)],
            "left_fade": 0.26, "right_fade": 0.48, "refl_alpha": 0.18,
            "shadow_edge_x": 26, "shadow_side": "right",
            "outline_g4": 170,
        }))
    if len(model.next_covers) >= 2:
        wing_specs.append((model.next_covers[1], {
            "cover_quad": [(430.0, 88.0), (516.0, 64.0), (516.0, 272.0), (430.0, 248.0)],
            "refl_quad": [(430.0, 251.0), (516.0, 275.0), (516.0, 353.0), (430.0, 309.0)],
            "left_fade": 0.48, "right_fade": 0.26, "refl_alpha": 0.18,
            "shadow_edge_x": 454, "shadow_side": "left",
            "outline_g4": 170,
        }))
    if len(model.prev_covers) >= 1:
        wing_specs.append((model.prev_covers[0], {
            "cover_quad": [(26.0, 52.0), (132.0, 78.0), (132.0, 258.0), (26.0, 284.0)],
            "refl_quad": [(26.0, 287.0), (132.0, 261.0), (132.0, 327.0), (26.0, 373.0)],
            "left_fade": 0.08, "right_fade": 0.28, "refl_alpha": 0.30,
            "shadow_edge_x": 112, "shadow_side": "right",
            "outline_g4": 85,
        }))
    if len(model.next_covers) >= 1:
        wing_specs.append((model.next_covers[0], {
            "cover_quad": [(348.0, 78.0), (454.0, 52.0), (454.0, 284.0), (348.0, 258.0)],
            "refl_quad": [(348.0, 261.0), (454.0, 287.0), (454.0, 373.0), (348.0, 327.0)],
            "left_fade": 0.28, "right_fade": 0.08, "refl_alpha": 0.30,
            "shadow_edge_x": 368, "shadow_side": "left",
            "outline_g4": 85,
        }))

    # 1. Prepare cover artworks and paint mirrored floor reflections onto smooth backdrop_l.
    prepared_wings: list[tuple[Image.Image, dict[str, object]]] = []
    for cover_bytes, cfg in wing_specs:
        art_l = _prep_coverflow_art(cover_bytes, 224, fmt)
        prepared_wings.append((art_l, cfg))
        refl_strip = _make_reflection_strip(art_l, frac=0.375, start_alpha=float(cfg["refl_alpha"]), power=2.2)
        refl_faded = _apply_horizontal_white_fade(
            refl_strip, float(cfg["left_fade"]) * 0.5, float(cfg["right_fade"]) * 0.5
        )
        warped_refl = _warp_quad_into_bbox(refl_faded, cfg["refl_quad"], (sw, sh))  # type: ignore[arg-type]
        if warped_refl is not None:
            r_img, r_mask, r_pos = warped_refl
            backdrop_l.paste(r_img, r_pos, r_mask)

    art0_l = _prep_coverflow_art(model.cover_bytes, 256, fmt)
    refl0 = _make_reflection_strip(art0_l, frac=0.375, start_alpha=0.44, power=2.2)
    backdrop_l.paste(refl0, (112, 299))

    # Ground contact shadow beneath center sleeve (y=348..351 in canvas -> sy=296..299)
    bdraw = ImageDraw.Draw(backdrop_l)
    for dy, val in enumerate((120, 175, 220, 242)):
        bdraw.line([(112, 296 + dy), (367, 296 + dy)], fill=val, width=1)

    # 2. Quantize reflections & shadows with ordered Bayer4 (clean fades, zero worm artifacts).
    stage = _bayer4_quantize_stage(backdrop_l, fmt)
    sdraw = ImageDraw.Draw(stage)
    if fmt == "gray4":
        sdraw.line([(24, 284), (456, 284)], fill=170, width=1)

    # 3. Composite perspective-tilted wing covers in back-to-front painter's order.
    for art_l, cfg in prepared_wings:
        faded = _apply_horizontal_white_fade(art_l, float(cfg["left_fade"]), float(cfg["right_fade"]))
        warped = _warp_quad_into_bbox(faded, cfg["cover_quad"], (sw, sh))  # type: ignore[arg-type]
        if warped is None:
            continue
        w_img, w_mask, (bx0, by0) = warped
        w_shadowed = _apply_overlap_cast_shadow(
            w_img,
            bx0=bx0,
            shadow_edge_x=int(cfg["shadow_edge_x"]),  # type: ignore[arg-type]
            shadow_side=str(cfg["shadow_side"]),
        )
        w_quant = _quantize_cover_l(w_shadowed, fmt)
        hard_mask = w_mask.point(lambda v: 255 if v >= 128 else 0, mode="L")
        stage.paste(w_quant, (bx0, by0), hard_mask)
        outline_col = int(cfg["outline_g4"]) if fmt == "gray4" else 0
        sdraw.polygon(cfg["cover_quad"], outline=outline_col, width=1)  # type: ignore[arg-type]

    # 4. Paste front-and-center hero sleeve (256x256 at x=112..368, sy=40..296) with crisp frame.
    center_quant = _quantize_cover_l(art0_l, fmt)
    stage.paste(center_quant, (112, 40))
    sdraw.rectangle([112, 40, 367, 295], outline=0, width=1)
    if fmt == "gray4" and _cover_needs_inner_keyline(model.cover_bytes, 256, fmt):
        sdraw.rectangle([113, 41, 366, 294], outline=170, width=1)

    canvas.paste(stage, (0, _COVERFLOW_STAGE_Y0))


def _format_portrait_meta_line(ym_display: str, track_count: int, lang: str) -> str:
    parts: list[str] = []
    if lang == "en":
        if ym_display:
            parts.append(f"Released {ym_display}")
        if track_count > 0:
            parts.append(f"{track_count} Track" if track_count == 1 else f"{track_count} Tracks")
    else:
        if ym_display:
            parts.append(f"发行于 {ym_display}")
        if track_count > 0:
            parts.append(f"收录 {track_count} 首")
    return " · ".join(parts)


def _render_sticky_card_image(model: RenderModel, orient: str, fmt: str) -> Image.Image:
    w, h = (800, 480) if orient == "landscape" else (480, 800)
    light_gray = 170 if fmt == "gray4" else 0
    lang = normalize_language(model.language)

    f_mono_b = _load_mono_font(17, bold=True)
    f_mono_top = _load_mono_font(15, bold=True)
    f_badge = _load_font(15, bold=True) if lang == "zh" else _load_mono_font(14, bold=True)
    f_idx_zh = _load_font(17, bold=True)
    f_artist = _load_font(22, bold=False)
    f_meta = _load_font(18, bold=True)
    f_bar_cjk = _load_font(18, bold=True)
    f_bar_en = _load_font(16, bold=True)

    # Layer 1: pure-black text & outlined shapes on white background (threshold v < 165 -> 0)
    ui_layer = Image.new("L", (w, h), 255)
    ui_draw = ImageDraw.Draw(ui_layer)

    # Layer 2: inverted white-on-black text & icons on black background (threshold v > 105 -> 255)
    inv_layer = Image.new("L", (w, h), 0)
    inv_draw = ImageDraw.Draw(inv_layer)
    inv_rects: list[tuple[int, int, int, int]] = []

    if orient == "landscape":
        tx, tw = 456, 324
        rx = tx + tw  # 780

        if model.playing:
            bw = _measure_status_badge_width(inv_draw, True, f_badge, language=lang)
            _draw_status_badge(inv_draw, tx, 20, True, f_badge, h=30, language=lang)
            inv_rects.append((tx, 20, tx + bw, 50))
        else:
            _draw_status_badge(ui_draw, tx, 20, False, f_badge, h=30, language=lang)

        if model.track_count > 0:
            trk_txt = f"{model.track_index + 1:02d} / {model.track_count:02d}"
            trk_w = int(round(ui_draw.textlength(trk_txt, font=f_mono_top)))
            _draw_text_centered_y(ui_draw, rx - trk_w, 20, 30, trk_txt, f_mono_top, fill=0)

        ui_draw.rectangle([tx, 62, rx - 1, 63], fill=0)

        title_src = model.track_title or model.album_name or ("就绪" if lang == "zh" else "Ready")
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
        if lang == "zh":
            _draw_text_centered_y(inv_draw, 20, 432, 48, "私人唱片架", f_bar_cjk, fill=255)
        else:
            _draw_text_centered_y(inv_draw, 20, 432, 48, "PAPERCRATE", f_mono_b, fill=255)
        if model.battery_pct is not None:
            _draw_bottom_battery(
                inv_draw, rx, 432, 48, model.battery_pct, model.ext_power,
                lang, f_mono_b, f_bar_cjk, icon_y=450, icon_gap=8, icon_scale=1.0,
            )
        inv_rects.append((0, 432, w, h))
    else:
        tx, tw = 24, 432
        rx = tx + tw  # 456
        meta_w = 424
        cx = w // 2  # 240

        f_header_zh = _load_font(16, bold=True)
        f_meta_cf = _load_font(17, bold=False)

        # Minimal top header (y=18..46)
        if lang == "zh":
            _draw_cjk_aligned_centered_y(ui_draw, tx, 18, 28, "私人唱片架", f_header_zh, fill=0)
            album_number = f"{model.album_index + 1:02d}" if model.album_index >= 0 else "--"
            shelf_idx_txt = f"第 {album_number} / {max(1, model.album_count):02d} 张"
            idx_w = int(round(_measure_cjk_aligned_text(ui_draw, shelf_idx_txt, f_idx_zh)))
            _draw_cjk_aligned_centered_y(ui_draw, rx - idx_w, 18, 28, shelf_idx_txt, f_idx_zh, fill=0)
        else:
            _draw_text_centered_y(ui_draw, tx, 18, 28, "COVER FLOW", f_mono_top, fill=0)
            album_number = f"{model.album_index + 1:02d}" if model.album_index >= 0 else "--"
            shelf_idx_txt = f"{album_number} / {max(1, model.album_count):02d}"
            idx_w = int(round(ui_draw.textlength(shelf_idx_txt, font=f_mono_top)))
            _draw_text_centered_y(ui_draw, rx - idx_w, 18, 28, shelf_idx_txt, f_mono_top, fill=0)

        # Classic Cover Flow centered album typography (y=512..668)
        album_src = model.album_name or model.track_title or ("私人唱片架" if lang == "zh" else "PaperCrate")
        lines, f_album = _wrap_title(ui_draw, album_src, meta_w, size_large=32, size_small=24, max_lines=2)
        line_h = 40 if len(lines) == 1 and f_album.size >= 30 else 32
        ty = 512
        for ln in lines:
            lw = int(round(ui_draw.textlength(ln, font=f_album)))
            ui_draw.text((cx - lw // 2, ty), ln, fill=0, font=f_album)
            ty += line_h

        artist_str = _truncate_text(ui_draw, model.artist, f_artist, meta_w)
        if artist_str:
            aw = int(round(ui_draw.textlength(artist_str, font=f_artist)))
            ui_draw.text((cx - aw // 2, ty + 8), artist_str, fill=0, font=f_artist)
            ty += 38

        _, ym_display = _format_publish_time(model.publish_time, language=lang)
        meta_raw = _format_portrait_meta_line(ym_display, model.track_count, lang)
        if meta_raw:
            if lang == "zh":
                meta_str = _truncate_cjk_aligned_text(ui_draw, meta_raw, f_meta_cf, meta_w)
                mw = int(round(_measure_cjk_aligned_text(ui_draw, meta_str, f_meta_cf)))
                _draw_cjk_aligned_text(ui_draw, cx - mw // 2, ty + 12, meta_str, f_meta_cf, fill=0)
            else:
                meta_str = _truncate_text(ui_draw, meta_raw, f_meta_cf, meta_w)
                mw = int(round(ui_draw.textlength(meta_str, font=f_meta_cf)))
                ui_draw.text((cx - mw // 2, ty + 12), meta_str, fill=0, font=f_meta_cf)

        inv_draw.rectangle([0, 752, w - 1, h - 1], fill=0)
        if lang == "zh":
            _draw_text_centered_y(inv_draw, tx, 752, 48, "横置放入播放", f_bar_cjk, fill=255)
        else:
            _draw_text_centered_y(inv_draw, tx, 752, 48, "Rotate to play", f_bar_en, fill=255)
        if model.battery_pct is not None:
            _draw_bottom_battery(
                inv_draw, rx, 752, 48, model.battery_pct, model.ext_power,
                lang, f_mono_b, f_bar_cjk, icon_y=770, icon_gap=8, icon_scale=1.0,
            )
        inv_rects.append((0, 752, w, h))

    canvas = (
        _finalize_pico_gray16_canvas(ui_layer, inv_layer, inv_rects)
        if fmt == "gray16"
        else _finalize_canvas(ui_layer, inv_layer, inv_rects)
    )
    if orient == "landscape":
        _paste_jewelcase_cover(canvas, model, DEFAULT_PROFILE, orient, fmt)
    else:
        _paste_sticky_coverflow_stage(canvas, model, fmt)
    draw = ImageDraw.Draw(canvas)

    if orient == "landscape":
        draw.line([(436, 16), (436, 415)], fill=light_gray, width=1)
        if model.track_count > 0:
            draw.line([(tx, 388), (rx - 1, 388)], fill=light_gray, width=1)
            _draw_track_ticks(draw, tx, 404, tw, model.track_index, model.track_count, light_gray)
    else:
        if model.album_count > 1:
            # Minimalist Cover Flow shelf scrubber (y=696..704, x=104..376)
            track_x0, track_y0, track_w, track_h = 104, 696, 272, 8
            track_fill = 170 if fmt == "gray4" else 255
            track_outline = 85 if fmt == "gray4" else 0
            draw.rounded_rectangle(
                [track_x0, track_y0, track_x0 + track_w - 1, track_y0 + track_h - 1],
                radius=4,
                fill=track_fill,
                outline=track_outline,
                width=1,
            )
            total = model.album_count
            idx = max(0, min(total - 1, model.album_index)) if model.album_index >= 0 else 0
            thumb_w = max(32, min(96, track_w // total))
            thumb_x = track_x0 + int(round((track_w - thumb_w) * (idx / (total - 1))))
            draw.rounded_rectangle(
                [thumb_x, track_y0, thumb_x + thumb_w - 1, track_y0 + track_h - 1],
                radius=4,
                fill=0,
            )
            chev_col = 85 if fmt == "gray4" else 0
            draw.line([(85, 694), (79, 700), (85, 706)], fill=chev_col, width=2)
            draw.line([(395, 694), (401, 700), (395, 706)], fill=chev_col, width=2)

    return _quantize_gray4_l(canvas) if fmt == "gray4" else canvas.convert("1", dither=Image.Dither.NONE).convert("L")


def _render_pico_card_image(model: RenderModel, orient: str, fmt: str) -> Image.Image:
    """Render Swiss-grid card for Read Pico 4.7" (1216x684 landscape or 684x1216 portrait)."""
    w, h = (PICO_WIRE_W, PICO_WIRE_H) if orient == "landscape" else (PICO_WIRE_H, PICO_WIRE_W)
    light_gray = 170 if fmt == "gray16" else 0
    lang = normalize_language(model.language)

    f_mono_b = _load_mono_font(22, bold=True)
    f_mono_top = _load_mono_font(22, bold=True)
    f_badge = _load_font(22, bold=True) if lang == "zh" else _load_mono_font(20, bold=True)
    f_idx_zh = _load_font(22, bold=True)
    f_artist = _load_font(32, bold=False)
    f_meta = _load_font(24, bold=False)
    f_bar_cjk = _load_font(24, bold=True)
    f_bar_en = _load_font(24, bold=True)

    ui_layer = Image.new("L", (w, h), 255)
    ui_draw = ImageDraw.Draw(ui_layer)

    inv_layer = Image.new("L", (w, h), 0)
    inv_draw = ImageDraw.Draw(inv_layer)
    inv_rects: list[tuple[int, int, int, int]] = []

    if orient == "landscape":
        # 1216 x 684 desktop player view: left floating cover stage + right typography + 64px bottom bar
        tx, tw = 648, 536
        rx = tx + tw  # 1184
        bar_top = 620

        badge_h = 44
        if model.playing:
            bw = _measure_status_badge_width(inv_draw, True, f_badge, pad_x=16, icon_w=16, gap=10, language=lang)
            _draw_status_badge(inv_draw, tx, 28, True, f_badge, h=badge_h, pad_x=16, icon_w=16, gap=10, language=lang)
            inv_rects.append((tx, 28, tx + bw, 28 + badge_h))
        else:
            _draw_status_badge(ui_draw, tx, 28, False, f_badge, h=badge_h, pad_x=16, icon_w=16, gap=10, language=lang)

        if model.track_count > 0:
            trk_txt = f"{model.track_index + 1:02d} / {model.track_count:02d}"
            trk_w = int(round(ui_draw.textlength(trk_txt, font=f_mono_top)))
            _draw_text_centered_y(ui_draw, rx - trk_w, 28, badge_h, trk_txt, f_mono_top, fill=0)

        ui_draw.rectangle([tx, 88, rx - 1, 90], fill=0)

        title_src = model.track_title or model.album_name or ("就绪" if lang == "zh" else "Ready")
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
        if lang == "zh":
            _draw_text_centered_y(inv_draw, 24, bar_top, h - bar_top, "私人唱片架 · 小纸", f_bar_cjk, fill=255)
        else:
            _draw_text_centered_y(inv_draw, 24, bar_top, h - bar_top, "PAPERCRATE · READ PICO", f_mono_b, fill=255)
        if model.battery_pct is not None:
            _draw_bottom_battery(
                inv_draw, rx, bar_top, h - bar_top, model.battery_pct, model.ext_power,
                lang, f_mono_b, f_bar_cjk, icon_y=bar_top + 23, icon_gap=12, icon_scale=1.5,
            )
        inv_rects.append((0, bar_top, w, h))
    else:
        # 684 x 1216 portrait record sleeve view: top floating cover stage + metadata + 64px bottom bar
        tx, tw = 34, 616
        rx = tx + tw  # 650
        bar_top = 1152

        if lang == "zh":
            album_number = f"{model.album_index + 1:02d}" if model.album_index >= 0 else "--"
            shelf_idx_txt = f"第 {album_number} / {max(1, model.album_count):02d} 张"
            _draw_cjk_aligned_text(ui_draw, tx, 712, shelf_idx_txt, f_idx_zh, fill=0)
        else:
            album_number = f"{model.album_index + 1:02d}" if model.album_index >= 0 else "--"
            shelf_idx_txt = f"NO. {album_number} / {max(1, model.album_count):02d}"
            ui_draw.text((tx, 712), shelf_idx_txt, fill=0, font=f_mono_b)

        ym_short, ym_display = _format_publish_time(model.publish_time, language=lang)
        if ym_short:
            _draw_text_right(ui_draw, rx, 712, ym_short, f_mono_b, fill=0)

        album_src = model.album_name or model.track_title or ("私人唱片架" if lang == "zh" else "PaperCrate")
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

        meta_raw = _format_portrait_meta_line(ym_display, model.track_count, lang)
        if meta_raw:
            if lang == "zh":
                meta_str = _truncate_cjk_aligned_text(ui_draw, meta_raw, f_meta, tw)
                _draw_cjk_aligned_text(ui_draw, tx, ty + 16, meta_str, f_meta, fill=0)
            else:
                meta_str = _truncate_text(ui_draw, meta_raw, f_meta, tw)
                ui_draw.text((tx, ty + 16), meta_str, fill=0, font=f_meta)

        inv_draw.rectangle([0, bar_top, w - 1, h - 1], fill=0)
        if lang == "zh":
            _draw_text_centered_y(inv_draw, tx, bar_top, h - bar_top, "横置放入播放", f_bar_cjk, fill=255)
        else:
            _draw_text_centered_y(inv_draw, tx, bar_top, h - bar_top, "Rotate to play", f_bar_en, fill=255)
        if model.battery_pct is not None:
            _draw_bottom_battery(
                inv_draw, rx, bar_top, h - bar_top, model.battery_pct, model.ext_power,
                lang, f_mono_b, f_bar_cjk, icon_y=bar_top + 23, icon_gap=12, icon_scale=1.5,
            )
        inv_rects.append((0, bar_top, w, h))

    canvas = (
        _finalize_pico_gray16_canvas(ui_layer, inv_layer, inv_rects)
        if fmt == "gray16"
        else _finalize_canvas(ui_layer, inv_layer, inv_rects)
    )
    _paste_jewelcase_cover(canvas, model, PICO_PROFILE, orient, fmt)
    draw = ImageDraw.Draw(canvas)

    if orient == "landscape":
        draw.line([(620, 24), (620, 596)], fill=light_gray, width=2)
        if model.track_count > 0:
            draw.line([(tx, 558), (rx - 1, 558)], fill=light_gray, width=2)
            _draw_track_ticks(draw, tx, 580, tw, model.track_index, model.track_count, light_gray, thick=6)
    else:
        draw.line([(tx, 756), (rx - 1, 756)], fill=light_gray, width=2)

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
        normalize_language(model.language),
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
    for tag, slot_list in ((b"P", model.prev_covers), (b"N", model.next_covers)):
        h.update(tag)
        h.update(len(slot_list).to_bytes(2, "big"))
        for item in slot_list:
            if item:
                h.update(b"1")
                h.update(hashlib.sha1(item).digest())
            else:
                h.update(b"0")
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
