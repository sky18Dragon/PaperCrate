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


def _make_gray4_palette() -> Image.Image:
    pal = Image.new("P", (1, 1))
    entries = [0, 0, 0, 85, 85, 85, 170, 170, 170, 255, 255, 255] * 64
    pal.putpalette(entries[:768])
    return pal


_GRAY4_PALETTE = _make_gray4_palette()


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


def pack_mono_48k(bsp_img_l: Image.Image) -> bytes:
    """Pack 480x800 L-mode image to 48000 bytes (1 bpp MSB first, 1=white, 0=black)."""
    if bsp_img_l.size != (BSP_W, BSP_H):
        raise ValueError(f"Expected {BSP_W}x{BSP_H}, got {bsp_img_l.size}")
    mono = bsp_img_l.convert("1", dither=Image.Dither.NONE)
    data = mono.tobytes()
    if len(data) != MONO_BYTES:
        raise RuntimeError(f"Unexpected mono payload size: {len(data)}")
    return data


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
            q = sq.convert("RGB").quantize(palette=_GRAY4_PALETTE, dither=Image.Dither.FLOYDSTEINBERG).convert("L")
            return _quantize_gray4_l(q)
        except Exception:
            pass

    # Clean fallback vinyl sleeve placeholder
    tile = Image.new("L", (size, size), 255)
    d = ImageDraw.Draw(tile)
    d.rectangle([0, 0, size - 1, size - 1], fill=170 if fmt == "gray4" else 255)
    cx, cy = size // 2, size // 2
    r_outer = int(size * 0.34)
    r_label = int(size * 0.13)
    r_hole = max(10, int(size * 0.032))
    d.ellipse([cx - r_outer, cy - r_outer, cx + r_outer, cy + r_outer], fill=0)
    d.ellipse([cx - r_label, cy - r_label, cx + r_label, cy + r_label], fill=170 if fmt == "gray4" else 255)
    d.ellipse([cx - r_hole, cy - r_hole, cx + r_hole, cy + r_hole], fill=255 if fmt == "gray4" else 0)
    return _quantize_gray4_l(tile) if fmt == "gray4" else tile.convert("1", dither=Image.Dither.NONE).convert("L")


def _draw_status_badge(
    draw: ImageDraw.ImageDraw,
    x: int,
    y: int,
    playing: bool,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
    h: int = 30,
) -> int:
    label = "PLAYING" if playing else "PAUSED"
    pad_x = 12
    icon_w = 12
    gap = 7
    text_w = int(round(draw.textlength(label, font=font)))
    w = pad_x + icon_w + gap + text_w + pad_x
    cy = y + h // 2
    ix = x + pad_x

    if playing:
        draw.rectangle([x, y, x + w - 1, y + h - 1], fill=0)
        draw.polygon([(ix + 1, cy - 6), (ix + 1, cy + 6), (ix + 11, cy)], fill=255)
        _draw_text_centered_y(draw, ix + icon_w + gap, y, h, label, font, fill=255)
    else:
        draw.rectangle([x, y, x + w - 1, y + h - 1], fill=255, outline=0, width=2)
        draw.rectangle([ix + 1, cy - 6, ix + 4, cy + 6], fill=0)
        draw.rectangle([ix + 8, cy - 6, ix + 11, cy + 6], fill=0)
        _draw_text_centered_y(draw, ix + icon_w + gap, y, h, label, font, fill=0)
    return w


def _measure_status_badge_width(
    draw: ImageDraw.ImageDraw,
    playing: bool,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
) -> int:
    label = "PLAYING" if playing else "PAUSED"
    return 12 + 12 + 7 + int(round(draw.textlength(label, font=font))) + 12


def _draw_battery_icon(
    draw: ImageDraw.ImageDraw,
    x: int,
    y: int,
    pct: int,
    ext_power: bool,
    fg: int = 255,
    bg: int = 0,
) -> int:
    draw.rectangle([x, y, x + 21, y + 11], outline=fg, width=2)
    draw.rectangle([x + 22, y + 3, x + 23, y + 8], fill=fg)
    inner_max = 15
    fill_w = max(2, int(round(inner_max * max(0, min(100, pct)) / 100.0)))
    draw.rectangle([x + 3, y + 3, x + 3 + fill_w - 1, y + 8], fill=fg)
    if ext_power:
        draw.rectangle([x + 9, y + 4, x + 12, y + 7], fill=bg)
    return 24


def _draw_track_ticks(
    draw: ImageDraw.ImageDraw,
    x: int,
    y: int,
    w: int,
    index: int,
    count: int,
    track_gray: int,
) -> None:
    count = max(1, count)
    idx = index % count
    if count > 18:
        draw.rectangle([x, y + 1, x + w - 1, y + 3], fill=track_gray)
        seg_w = max(20, w // count)
        sx = x if count == 1 else x + int(round((w - seg_w) * (idx / (count - 1))))
        draw.rectangle([sx, y, sx + seg_w - 1, y + 4], fill=0)
        return

    gap = 4
    step = (w + gap) / count
    for i in range(count):
        sx0 = x + int(round(i * step))
        sx1 = (x + w - 1) if (i == count - 1) else (x + int(round((i + 1) * step)) - gap - 1)
        if i == idx:
            draw.rectangle([sx0, y - 2, sx1, y + 3], fill=0)
        else:
            draw.rectangle([sx0, y, sx1, y + 1], fill=track_gray)


def render_card_image(model: RenderModel, orient: str, fmt: str) -> Image.Image:
    """Render card in requested orientation (800x480 or 480x800) and format ('gray4' | 'mono')."""
    if orient not in ("landscape", "portrait"):
        raise ValueError(f"Unsupported orient: {orient}")
    if fmt not in ("gray4", "mono"):
        raise ValueError(f"Unsupported fmt: {fmt}")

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
        # Landscape: CD/DVD Player (Now Playing — Song info ONLY, no album metadata)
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

        # Bottom TRMNL solid-black bar (y=432..480) via inv_layer
        inv_draw.rectangle([0, 432, w - 1, h - 1], fill=0)
        _draw_text_centered_y(inv_draw, 20, 432, 48, "PAPERCRATE", f_mono_b, fill=255)
        if model.battery_pct is not None:
            pct_txt = f"{'USB ' if model.ext_power else ''}{model.battery_pct}%"
            pct_w = int(round(inv_draw.textlength(pct_txt, font=f_mono_b)))
            _draw_text_centered_y(inv_draw, rx - pct_w, 432, 48, pct_txt, f_mono_b, fill=255)
            _draw_battery_icon(inv_draw, rx - pct_w - 8 - 24, 450, model.battery_pct, model.ext_power, fg=255, bg=0)
        inv_rects.append((0, 432, w, h))
    else:
        # Portrait: Record Store Album Sleeve (Album info ONLY — no playback status)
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

        # Bottom TRMNL solid-black bar (y=752..800) via inv_layer
        inv_draw.rectangle([0, 752, w - 1, h - 1], fill=0)
        _draw_text_centered_y(inv_draw, tx, 752, 48, "横置放入播放", f_bar_cjk, fill=255)
        if model.battery_pct is not None:
            pct_txt = f"{model.battery_pct}%"
            pct_w = int(round(inv_draw.textlength(pct_txt, font=f_mono_b)))
            _draw_text_centered_y(inv_draw, rx - pct_w, 752, 48, pct_txt, f_mono_b, fill=255)
            _draw_battery_icon(inv_draw, rx - pct_w - 8 - 24, 770, model.battery_pct, model.ext_power, fg=255, bg=0)
        inv_rects.append((0, 752, w, h))

    canvas = ui_layer.point(lambda v: 0 if v < 165 else 255, mode="L")
    inv_sharp = inv_layer.point(lambda v: 255 if v > 105 else 0, mode="L")
    for x0, y0, x1, y1 in inv_rects:
        canvas.paste(inv_sharp.crop((x0, y0, x1, y1)), (x0, y0))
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


def _model_cache_key(model: RenderModel, orient: str, fmt: str) -> str:
    h = hashlib.sha1()
    for field in (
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


def render_bsp_payload(model: RenderModel, orient: str, fmt: str) -> bytes:
    key = _model_cache_key(model, orient, fmt)
    with _FRAME_CACHE_LOCK:
        cached = _FRAME_CACHE.get(key)
        if cached is not None:
            _FRAME_CACHE.move_to_end(key)
            return cached

    img = render_card_image(model, orient=orient, fmt=fmt)
    bsp_img = orient_to_bsp(img, orient=orient)
    payload = pack_gray4_96k(bsp_img) if fmt == "gray4" else pack_mono_48k(bsp_img)

    with _FRAME_CACHE_LOCK:
        _FRAME_CACHE[key] = payload
        _FRAME_CACHE.move_to_end(key)
        while len(_FRAME_CACHE) > _FRAME_CACHE_MAX:
            _FRAME_CACHE.popitem(last=False)
    return payload
