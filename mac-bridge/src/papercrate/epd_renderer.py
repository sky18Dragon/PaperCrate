from __future__ import annotations

import hashlib
import io
import math
import threading
from collections import OrderedDict
from dataclasses import dataclass, replace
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

_EN_MONTHS = ("Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec")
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


def _bundled_font_candidates(bold: bool) -> list[tuple[str, int]]:
    if FONTS_DIR is None or not FONTS_DIR.exists():
        return []
    names = [
        ("Hiragino Sans GB.ttc", 2 if bold else 0),
        ("STHeiti Medium.ttc", 1 if bold else 0),
        ("NotoSansCJKsc-Bold.otf" if bold else "NotoSansCJKsc-Regular.otf", 0),
    ]
    return [(str(FONTS_DIR / n), idx) for n, idx in names if (FONTS_DIR / n).exists()]


def _load_font(size: int, bold: bool = False) -> ImageFont.ImageFont | ImageFont.FreeTypeFont:
    candidates = [*_bundled_font_candidates(bold=bold), *(BOLD_FONT_CANDIDATES if bold else REGULAR_FONT_CANDIDATES)]
    for path_str, index in candidates:
        if Path(path_str).exists():
            try:
                return ImageFont.truetype(path_str, size=size, index=index)
            except OSError:
                continue
    return ImageFont.load_default()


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
    up_next: tuple[str, ...] = ()  # titles of the tracks after track_index (portrait "Up Next")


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
    # Portrait now-playing: centred case, Sticky at 84 % of the original 328 px artwork.
    (DEFAULT_PROFILE, "portrait"): _JewelCaseSpec(
        stage_w=480, stage_h=373, cx=81, cy=27, tray_w=29, art_sz=276,
        pad_tb=3, pad_r=4, ext_r=8, ext_b=7, rib_step=3, hinge_h=13, tab_w=13, tab_h=3,
        cast_gray=(12, 17, 10, 0.80), contact_gray=(4, 5, 3, 0.54), cast_mono=(10, 14, 6, 0.70),
    ),
    (PICO_PROFILE, "portrait"): _JewelCaseSpec(
        stage_w=684, stage_h=634, cx=73, cy=48, tray_w=50, art_sz=468,
        pad_tb=6, pad_r=7, ext_r=13, ext_b=11, rib_step=6, hinge_h=22, tab_w=24, tab_h=5,
        cast_gray=(5, 7, 4, 0.62), contact_gray=(2, 3, 2, 0.55), cast_mono=(15, 20, 9, 0.70),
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


# Sticky landscape Cover Flow shelf geometry (800x480 canvas, stage occupies the top band).
_COVERFLOW_W = 800
_COVERFLOW_STAGE_H = 384
_COVERFLOW_ART = 300
_COVERFLOW_WING_ART = 270
_COVERFLOW_X0 = (_COVERFLOW_W - _COVERFLOW_ART) // 2  # 250
_COVERFLOW_Y0 = 40
_COVERFLOW_REFL_FRAC = 0.12


@dataclass(frozen=True)
class _CoverflowWing:
    """Left-side wing slot; right-side slots are mirrored around the canvas centre."""

    outer_x: int
    inner_x: int
    inset_outer: int
    inset_inner: int
    refl_outer: int
    refl_inner: int
    fade_outer: float
    fade_inner: float
    refl_alpha: float
    shadow_edge_x: int
    outline_g4: int


# Near wings tuck 20 px under the hero sleeve; far wings tuck 24 px under the near wings.
_COVERFLOW_NEAR = _CoverflowWing(120, 270, 15, 46, 30, 22, 0.08, 0.28, 0.30, _COVERFLOW_X0, 85)
_COVERFLOW_FAR = _CoverflowWing(20, 144, 31, 59, 26, 18, 0.26, 0.48, 0.18, 120, 170)


@dataclass(frozen=True)
class _CoverflowLayout:
    """Complete Cover Flow stage geometry for one landscape canvas."""

    canvas_w: int
    stage_h: int
    art: int
    wing_art: int
    x0: int
    y0: int
    refl_frac: float
    near: _CoverflowWing
    far: _CoverflowWing
    floor_margin: int = 24
    shadow_w: int = 12


_STICKY_COVERFLOW = _CoverflowLayout(
    canvas_w=_COVERFLOW_W, stage_h=_COVERFLOW_STAGE_H, art=_COVERFLOW_ART, wing_art=_COVERFLOW_WING_ART,
    x0=_COVERFLOW_X0, y0=_COVERFLOW_Y0, refl_frac=_COVERFLOW_REFL_FRAC,
    near=_COVERFLOW_NEAR, far=_COVERFLOW_FAR,
)


def _scale_coverflow_layout(base: _CoverflowLayout, scale: float, canvas_w: int) -> _CoverflowLayout:
    """Uniformly scale a Cover Flow layout and centre it horizontally on a wider canvas."""
    off = (canvas_w - base.canvas_w * scale) / 2.0

    def sx(x: int) -> int:
        return int(round(off + x * scale))

    def s(v: int) -> int:
        return int(round(v * scale))

    def wing(wg: _CoverflowWing) -> _CoverflowWing:
        return _CoverflowWing(
            sx(wg.outer_x), sx(wg.inner_x), s(wg.inset_outer), s(wg.inset_inner),
            s(wg.refl_outer), s(wg.refl_inner), wg.fade_outer, wg.fade_inner, wg.refl_alpha,
            sx(wg.shadow_edge_x), wg.outline_g4,
        )

    art = s(base.art)
    return _CoverflowLayout(
        canvas_w=canvas_w, stage_h=s(base.stage_h), art=art, wing_art=s(base.wing_art),
        x0=(canvas_w - art) // 2, y0=s(base.y0), refl_frac=base.refl_frac,
        near=wing(base.near), far=wing(base.far),
        floor_margin=s(base.floor_margin), shadow_w=s(base.shadow_w),
    )


# Read Pico landscape shelf: Sticky geometry scaled by panel height (684 / 480 = 1.425).
_PICO_COVERFLOW_SCALE = PICO_WIRE_H / 480.0
_PICO_COVERFLOW = _scale_coverflow_layout(_STICKY_COVERFLOW, _PICO_COVERFLOW_SCALE, PICO_WIRE_W)


def _coverflow_wing_geometry(
    wing: _CoverflowWing, side: str, layout: _CoverflowLayout = _STICKY_COVERFLOW
) -> dict[str, object]:
    """Build perspective cover/reflection quads (TL, TR, BR, BL) for one wing slot."""
    cw = layout.canvas_w
    bottom = layout.y0 + layout.art
    yo0, yo1 = layout.y0 + wing.inset_outer, bottom - wing.inset_outer
    yi0, yi1 = layout.y0 + wing.inset_inner, bottom - wing.inset_inner
    ro, ri = yo1 + 3, yi1 + 3
    if side == "left":
        o, i = float(wing.outer_x), float(wing.inner_x)
        return {
            "cover_quad": [(o, yo0), (i, yi0), (i, yi1), (o, yo1)],
            "refl_quad": [(o, ro), (i, ri), (i, ri + wing.refl_inner), (o, ro + wing.refl_outer)],
            "left_fade": wing.fade_outer, "right_fade": wing.fade_inner, "refl_alpha": wing.refl_alpha,
            "shadow_edge_x": wing.shadow_edge_x, "shadow_side": "right", "outline_g4": wing.outline_g4,
        }
    o, i = float(cw - wing.outer_x), float(cw - wing.inner_x)
    return {
        "cover_quad": [(i, yi0), (o, yo0), (o, yo1), (i, yi1)],
        "refl_quad": [(i, ri), (o, ro), (o, ro + wing.refl_outer), (i, ri + wing.refl_inner)],
        "left_fade": wing.fade_inner, "right_fade": wing.fade_outer, "refl_alpha": wing.refl_alpha,
        "shadow_edge_x": cw - wing.shadow_edge_x, "shadow_side": "left", "outline_g4": wing.outline_g4,
    }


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


def _paste_coverflow_stage(
    canvas: Image.Image,
    model: RenderModel,
    fmt: str,
    layout: _CoverflowLayout = _STICKY_COVERFLOW,
) -> None:
    """Composite the 2.5D Cover Flow record shelf stage onto a landscape canvas (top band)."""
    sw, sh = layout.canvas_w, layout.stage_h
    grayscale = fmt in ("gray4", "gray16")
    backdrop_l = Image.new("L", (sw, sh), 255)

    # Back-to-front painter's order: far wings, then near wings.
    wing_specs: list[tuple[bytes | None, dict[str, object]]] = []
    if len(model.prev_covers) >= 2:
        wing_specs.append((model.prev_covers[1], _coverflow_wing_geometry(layout.far, "left", layout)))
    if len(model.next_covers) >= 2:
        wing_specs.append((model.next_covers[1], _coverflow_wing_geometry(layout.far, "right", layout)))
    if len(model.prev_covers) >= 1:
        wing_specs.append((model.prev_covers[0], _coverflow_wing_geometry(layout.near, "left", layout)))
    if len(model.next_covers) >= 1:
        wing_specs.append((model.next_covers[0], _coverflow_wing_geometry(layout.near, "right", layout)))

    # 1. Prepare cover artworks and paint mirrored floor reflections onto smooth backdrop_l.
    prepared_wings: list[tuple[Image.Image, dict[str, object]]] = []
    for cover_bytes, cfg in wing_specs:
        art_l = _prep_coverflow_art(cover_bytes, layout.wing_art, fmt)
        prepared_wings.append((art_l, cfg))
        refl_strip = _make_reflection_strip(
            art_l, frac=layout.refl_frac, start_alpha=float(cfg["refl_alpha"]), power=2.2
        )
        refl_faded = _apply_horizontal_white_fade(
            refl_strip, float(cfg["left_fade"]) * 0.5, float(cfg["right_fade"]) * 0.5
        )
        warped_refl = _warp_quad_into_bbox(refl_faded, cfg["refl_quad"], (sw, sh))  # type: ignore[arg-type]
        if warped_refl is not None:
            r_img, r_mask, r_pos = warped_refl
            backdrop_l.paste(r_img, r_pos, r_mask)

    x0, y0, art = layout.x0, layout.y0, layout.art
    y1 = y0 + art
    art0_l = _prep_coverflow_art(model.cover_bytes, art, fmt)
    refl0 = _make_reflection_strip(art0_l, frac=layout.refl_frac, start_alpha=0.44, power=2.2)
    backdrop_l.paste(refl0, (x0, y1 + 3))

    # Ground contact shadow directly beneath the hero sleeve.
    bdraw = ImageDraw.Draw(backdrop_l)
    for dy, val in enumerate((120, 175, 220)):
        bdraw.line([(x0, y1 + dy), (x0 + art - 1, y1 + dy)], fill=val, width=1)

    # 2. Quantize reflections & shadows with ordered Bayer4 (clean fades, zero worm artifacts).
    stage = _bayer4_quantize_stage(backdrop_l, fmt)
    sdraw = ImageDraw.Draw(stage)
    if grayscale:
        floor_y = y1 - layout.near.inset_outer
        sdraw.line([(layout.floor_margin, floor_y), (sw - 1 - layout.floor_margin, floor_y)], fill=170, width=1)

    # 3. Composite perspective-tilted wing covers.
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
            shadow_w=layout.shadow_w,
        )
        w_quant = _quantize_cover_l(w_shadowed, fmt)
        hard_mask = w_mask.point(lambda v: 255 if v >= 128 else 0, mode="L")
        stage.paste(w_quant, (bx0, by0), hard_mask)
        outline_col = int(cfg["outline_g4"]) if grayscale else 0
        sdraw.polygon(cfg["cover_quad"], outline=outline_col, width=1)  # type: ignore[arg-type]

    # 4. Front-and-center hero sleeve with crisp frame.
    stage.paste(_quantize_cover_l(art0_l, fmt), (x0, y0))
    sdraw.rectangle([x0, y0, x0 + art - 1, y1 - 1], outline=0, width=1)
    if grayscale and _cover_needs_inner_keyline(model.cover_bytes, art, fmt):
        sdraw.rectangle([x0 + 1, y0 + 1, x0 + art - 2, y1 - 2], outline=170, width=1)

    canvas.paste(stage, (0, 0))


def _draw_corner_battery(
    draw: ImageDraw.ImageDraw,
    rx: int,
    y: int,
    pct: int,
    ext_power: bool,
    scale: float = 1.25,
) -> None:
    """Right-aligned top-corner battery glyph (black on white) without a percentage label.

    The fill snaps to 5 levels (matching Sticky firmware's report policy) so SoC drift inside a
    level renders an identical frame instead of a visually empty e-paper refresh.
    """
    icon_w = int(round(21 * scale)) + max(2, int(round(2 * scale))) + 1
    _draw_battery_icon(draw, rx - icon_w, y, _battery_level_pct(pct), ext_power, fg=0, bg=255, scale=scale)


def _battery_level_pct(pct: int, levels: int = 5) -> int:
    """Snap 0..100 SoC up to its icon level: 81-100 -> 100, ..., 0-20 -> 20."""
    step = 100 // levels
    level = max(1, min(levels, (max(0, min(100, pct)) + step - 1) // step))
    return level * step


def _draw_centered_line(
    draw: ImageDraw.ImageDraw,
    cx: int,
    y: int,
    text: str,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    max_w: int,
) -> None:
    txt = _truncate_text(draw, text, font, max_w)
    tw = int(round(draw.textlength(txt, font=font)))
    draw.text((cx - tw // 2, y), txt, fill=0, font=font)


# ---------------------------------------------------------------------------------------------
# Portrait now-playing (Apple HIG "Now Playing"): artwork -> title/subtitle -> Up Next on top,
# progress + glyph-only transport anchored to the bottom edge. Geometry is fixed per profile so
# firmware tap zones (NP_* in core/now_playing_hit.h, protocol/spec.md) can mirror it exactly.
# ---------------------------------------------------------------------------------------------
_PICO_UI_SCALE = PICO_WIRE_H / BSP_W  # 684 / 480 = 1.425
NOW_PLAYING_ROWS = 3


@dataclass(frozen=True)
class NowPlayingLayout:
    w: int
    h: int
    k: float
    title_y: int
    sub_y: int
    header_y: int
    list_top: int
    row_h: int
    rows: int
    bar_y: int
    bar_h: int
    cap_y: int
    ctrl_top: int
    ctrl_h: int
    tap_ctrl_top: int  # transport tap zone starts slightly above the glyph row

    def s(self, v: float) -> int:
        return int(round(v * self.k))


def _make_now_playing_layout(
    w: int,
    h: int,
    k: float,
    title_y: int,
    rows: int = NOW_PLAYING_ROWS,
    row_h: int = 40,
    sub_gap: int = 38,
    section_gap: int = 40,
    header_gap: int = 30,
) -> NowPlayingLayout:
    """Vertical rhythm of the portrait player; gaps are in Sticky units and scaled by `k`."""
    s = lambda v: int(round(v * k))  # noqa: E731  (8-pt grid in Sticky units)
    sub_y = title_y + s(sub_gap)
    header_y = sub_y + s(section_gap)
    list_top = header_y + s(header_gap)
    ctrl_h = s(72)  # >= 44 pt hit target
    ctrl_top = h - s(24) - ctrl_h
    cap_y = ctrl_top - s(8) - s(13)
    bar_h = max(4, s(5))
    bar_y = cap_y - s(8) - bar_h
    return NowPlayingLayout(
        w=w, h=h, k=k, title_y=title_y, sub_y=sub_y, header_y=header_y, list_top=list_top,
        row_h=s(row_h), rows=rows, bar_y=bar_y, bar_h=bar_h, cap_y=cap_y,
        ctrl_top=ctrl_top, ctrl_h=ctrl_h, tap_ctrl_top=ctrl_top - s(16),
    )


NOW_PLAYING_LAYOUT: dict[str, NowPlayingLayout] = {
    # Sticky: text starts below the dithered gray4 cast shadow (portrait stage_h = 373). Three
    # Up Next rows end at y = 644, 26 px above the progress bar.
    DEFAULT_PROFILE: _make_now_playing_layout(
        BSP_W, BSP_H, 1.0, title_y=380, row_h=46, sub_gap=40, section_gap=54, header_gap=32,
    ),
    # Read Pico: tight gray16 shadow, so text starts 24 pt below the case bottom edge (539).
    PICO_PROFILE: _make_now_playing_layout(PICO_WIRE_H, PICO_WIRE_W, _PICO_UI_SCALE, title_y=573),
}


def _np_backward(draw: ImageDraw.ImageDraw, cx: int, cy: int, u: int) -> None:
    """SF Symbols-style backward.fill: two left-pointing triangles meeting at the centre."""
    a = int(u * 1.15)
    draw.polygon([(cx, cy - u), (cx, cy + u), (cx - a, cy)], fill=0)
    draw.polygon([(cx + a, cy - u), (cx + a, cy + u), (cx, cy)], fill=0)


def _np_forward(draw: ImageDraw.ImageDraw, cx: int, cy: int, u: int) -> None:
    a = int(u * 1.15)
    draw.polygon([(cx, cy - u), (cx, cy + u), (cx + a, cy)], fill=0)
    draw.polygon([(cx - a, cy - u), (cx - a, cy + u), (cx, cy)], fill=0)


def _np_pause(draw: ImageDraw.ImageDraw, cx: int, cy: int, u: int) -> None:
    bw, gap, r = int(u * 0.55), int(u * 0.5), max(2, int(u * 0.14))
    draw.rounded_rectangle([cx - gap // 2 - bw, cy - u, cx - gap // 2, cy + u], radius=r, fill=0)
    draw.rounded_rectangle([cx + gap // 2, cy - u, cx + gap // 2 + bw, cy + u], radius=r, fill=0)


def _np_play(draw: ImageDraw.ImageDraw, cx: int, cy: int, u: int) -> None:
    draw.polygon([(cx - int(u * 0.7), cy - u), (cx - int(u * 0.7), cy + u), (cx + u, cy)], fill=0)


def _render_now_playing(model: RenderModel, profile: str, fmt: str) -> Image.Image:
    lay = NOW_PLAYING_LAYOUT[profile]
    s = lay.s
    w, h = lay.w, lay.h
    zh = normalize_language(model.language) == "zh"
    mid = {"gray16": 102, "gray4": 85}.get(fmt, 0)     # caption labels
    light = {"gray16": 187, "gray4": 170}.get(fmt, 0)  # separators / track remainder

    canvas = Image.new("L", (w, h), 255)
    _paste_jewelcase_cover(canvas, model, profile, "portrait", fmt)
    draw = ImageDraw.Draw(canvas)

    tx = s(24)
    tw = w - 2 * tx
    rx = tx + tw
    f_title = _load_font(s(28), bold=True)
    f_sub = _load_font(s(19))
    f_cap = _load_font(s(13))
    f_hdr = _load_font(s(17), bold=True)
    f_row = _load_font(s(18))

    # Title (primary) + "artist — album" (secondary), leading aligned. The secondary line is pure black
    # too: thin strokes in mid gray have no solid core on e-paper, so size and weight set the hierarchy.
    title = model.track_title or model.album_name or ("就绪" if zh else "Ready")
    draw.text((tx, lay.title_y), _truncate_text(draw, title, f_title, tw), fill=0, font=f_title)
    parts = [model.artist] + ([model.album_name] if model.album_name and model.album_name != title else [])
    sub = " — ".join(p for p in parts if p)
    if sub:
        draw.text((tx, lay.sub_y), _truncate_text(draw, sub, f_sub, tw), fill=0, font=f_sub)

    # Up Next: bold section header, title rows with full-width hairline separators.
    if model.up_next:
        draw.text((tx, lay.header_y), "接下来播放" if zh else "Up Next", fill=0, font=f_hdr)
        for i, name in enumerate(model.up_next[: lay.rows]):
            y = lay.list_top + i * lay.row_h
            draw.line([(tx, y), (rx - 1, y)], fill=light, width=1)
            cy = y + lay.row_h // 2
            draw.text((tx, cy - f_row.size * 0.62), _truncate_text(draw, name, f_row, tw), fill=0, font=f_row)

    # Album position capsule (no knob; e-paper cannot animate elapsed time) + caption labels.
    if model.track_count > 0:
        pos = max(1, min(model.track_index + 1, model.track_count))
        r = lay.bar_h // 2
        if fmt == "mono":
            mid_y = lay.bar_y + lay.bar_h // 2
            draw.line([(tx, mid_y), (rx - 1, mid_y)], fill=0, width=1)
        else:
            draw.rounded_rectangle([tx, lay.bar_y, rx - 1, lay.bar_y + lay.bar_h], radius=r, fill=light)
        draw.rounded_rectangle([tx, lay.bar_y, tx + int(tw * pos / model.track_count), lay.bar_y + lay.bar_h],
                               radius=r, fill=0)
        left = f"第 {pos} 首" if zh else f"Track {pos}"
        right = f"共 {model.track_count} 首" if zh else f"of {model.track_count}"
        draw.text((tx, lay.cap_y), left, fill=mid, font=f_cap)
        draw.text((rx - draw.textlength(right, font=f_cap), lay.cap_y), right, fill=mid, font=f_cap)

    # Glyph-only transport; each third of the width is one tap target (firmware NP_* zones).
    cy = lay.ctrl_top + lay.ctrl_h // 2
    _np_backward(draw, tx + int(tw * 0.18), cy, s(15))
    (_np_pause if model.playing else _np_play)(draw, tx + int(tw * 0.5), cy, s(22))
    _np_forward(draw, tx + int(tw * 0.82), cy, s(15))

    if model.battery_pct is not None:
        if profile == PICO_PROFILE:
            _draw_corner_battery(draw, w - 34, 30, model.battery_pct, model.ext_power, scale=1.75)
        else:
            _draw_corner_battery(draw, w - 24, 22, model.battery_pct, model.ext_power)

    if fmt == "gray4":
        return _quantize_gray4_l(canvas)
    if fmt == "gray16":
        return _quantize_gray16_l(canvas)
    return canvas.convert("1", dither=Image.Dither.NONE).convert("L")


def _render_sticky_landscape_image(model: RenderModel, fmt: str) -> Image.Image:
    """Sticky landscape: Cover Flow record shelf with album title + artist below the stage."""
    w, h = 800, 480
    lang = normalize_language(model.language)
    f_artist = _load_font(22, bold=False)

    # Layer 1: pure-black text on white (threshold v < 165 -> 0); no inverted elements here.
    ui_layer = Image.new("L", (w, h), 255)
    ui_draw = ImageDraw.Draw(ui_layer)
    inv_layer = Image.new("L", (w, h), 0)

    # Album title + artist centered below the enlarged Cover Flow stage (y=388..458).
    cx, meta_w = w // 2, 640
    album_src = model.album_name or model.track_title or ("私人唱片架" if lang == "zh" else "PaperCrate")
    lines, f_album = _wrap_title(ui_draw, album_src, meta_w, size_large=30, size_small=24, max_lines=1)
    _draw_centered_line(ui_draw, cx, 390, lines[0] if lines else "", f_album, meta_w)
    if model.artist:
        _draw_centered_line(ui_draw, cx, 430, model.artist, f_artist, meta_w)

    canvas = _finalize_canvas(ui_layer, inv_layer, [])
    _paste_coverflow_stage(canvas, model, fmt)
    draw = ImageDraw.Draw(canvas)
    if model.battery_pct is not None:
        _draw_corner_battery(draw, w - 24, 16, model.battery_pct, model.ext_power)

    return _quantize_gray4_l(canvas) if fmt == "gray4" else canvas.convert("1", dither=Image.Dither.NONE).convert("L")


def _render_pico_landscape_image(model: RenderModel, fmt: str) -> Image.Image:
    """Read Pico landscape: scaled Cover Flow record shelf mirroring Sticky."""
    w, h = PICO_WIRE_W, PICO_WIRE_H
    lang = normalize_language(model.language)
    f_artist = _load_font(32, bold=False)

    ui_layer = Image.new("L", (w, h), 255)
    ui_draw = ImageDraw.Draw(ui_layer)
    inv_layer = Image.new("L", (w, h), 0)

    # Album title + artist centered below the scaled Cover Flow stage (stage height 547).
    cx, meta_w = w // 2, 912
    album_src = model.album_name or model.track_title or ("私人唱片架" if lang == "zh" else "PaperCrate")
    lines, f_album = _wrap_title(ui_draw, album_src, meta_w, size_large=44, size_small=34, max_lines=1)
    _draw_centered_line(ui_draw, cx, 556, lines[0] if lines else "", f_album, meta_w)
    if model.artist:
        _draw_centered_line(ui_draw, cx, 614, model.artist, f_artist, meta_w)

    canvas = (
        _finalize_pico_gray16_canvas(ui_layer, inv_layer, [])
        if fmt == "gray16"
        else _finalize_canvas(ui_layer, inv_layer, [])
    )
    _paste_coverflow_stage(canvas, model, fmt, _PICO_COVERFLOW)
    draw = ImageDraw.Draw(canvas)
    if model.battery_pct is not None:
        _draw_corner_battery(draw, w - 34, 22, model.battery_pct, model.ext_power, scale=1.75)

    return _quantize_gray16_l(canvas) if fmt == "gray16" else canvas.convert("1", dither=Image.Dither.NONE).convert("L")


# Japanese punctuation missing from the CJK fonts above (drawn as a tofu box) -> same-width glyphs they have.
_GLYPH_FALLBACKS = str.maketrans({"\u30fb": "\u00b7", "\uff65": "\u00b7", "\u301c": "\uff5e"})  # ・ ･ -> ·, 〜 -> ～


def _with_drawable_text(model: RenderModel) -> RenderModel:
    return replace(
        model,
        album_name=(model.album_name or "").translate(_GLYPH_FALLBACKS),
        track_title=(model.track_title or "").translate(_GLYPH_FALLBACKS),
        artist=(model.artist or "").translate(_GLYPH_FALLBACKS),
        up_next=tuple((name or "").translate(_GLYPH_FALLBACKS) for name in model.up_next),
    )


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
    model = _with_drawable_text(model)
    if orient == "portrait":
        return _render_now_playing(model, prof.profile_id, fmt)
    if prof.profile_id == DEFAULT_PROFILE:
        return _render_sticky_landscape_image(model, fmt)
    return _render_pico_landscape_image(model, fmt)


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
        "\x1f".join(model.up_next),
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
