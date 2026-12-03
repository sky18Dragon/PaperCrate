from __future__ import annotations

import io
from dataclasses import dataclass
from pathlib import Path
from PIL import Image, ImageDraw, ImageEnhance, ImageFont, ImageOps

BSP_W = 480
BSP_H = 800
MONO_BYTES = (BSP_W // 8) * BSP_H   # 48000
GRAY4_BYTES = (BSP_W // 4) * BSP_H  # 96000

BOLD_FONT_CANDIDATES: tuple[tuple[str, int], ...] = (
    ("/System/Library/Fonts/Hiragino Sans GB.ttc", 2),
    ("/System/Library/Fonts/STHeiti Medium.ttc", 1),
    ("/System/Library/Fonts/STHeiti Medium.ttc", 0),
    ("/System/Library/Fonts/Hiragino Sans GB.ttc", 0),
    ("/System/Library/Fonts/PingFang.ttc", 0),
)

REGULAR_FONT_CANDIDATES: tuple[tuple[str, int], ...] = (
    ("/System/Library/Fonts/STHeiti Medium.ttc", 1),
    ("/System/Library/Fonts/Hiragino Sans GB.ttc", 2),
    ("/System/Library/Fonts/STHeiti Medium.ttc", 0),
    ("/System/Library/Fonts/Hiragino Sans GB.ttc", 0),
    ("/System/Library/Fonts/PingFang.ttc", 0),
)


def _make_gray4_palette() -> Image.Image:
    pal = Image.new("P", (1, 1))
    entries = [0, 0, 0, 85, 85, 85, 170, 170, 170, 255, 255, 255] * 64
    pal.putpalette(entries[:768])
    return pal


_GRAY4_PALETTE = _make_gray4_palette()


def _load_font(size: int, bold: bool = False) -> ImageFont.ImageFont | ImageFont.FreeTypeFont:
    candidates = BOLD_FONT_CANDIDATES if bold else REGULAR_FONT_CANDIDATES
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
    trimmed = text
    while len(trimmed) > 1 and draw.textlength(trimmed + "…", font=font) > max_w:
        trimmed = trimmed[:-1]
    return trimmed + "…"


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
    shelf_label: str
    mode_label: str
    album_name: str
    track_title: str
    artist: str
    playing: bool
    album_index: int
    album_count: int
    track_index: int = 0
    track_count: int = 0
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

    # Clean fallback vinyl placeholder
    tile = Image.new("L", (size, size), 255)
    d = ImageDraw.Draw(tile)
    d.rectangle([0, 0, size - 1, size - 1], fill=240)
    cx, cy = size // 2, size // 2
    d.ellipse([cx - 120, cy - 120, cx + 120, cy + 120], fill=0)
    d.ellipse([cx - 46, cy - 46, cx + 46, cy + 46], fill=170)
    d.ellipse([cx - 12, cy - 12, cx + 12, cy + 12], fill=255)
    return _quantize_gray4_l(tile) if fmt == "gray4" else tile.convert("1", dither=Image.Dither.NONE).convert("L")


def _draw_status_badge(
    draw: ImageDraw.ImageDraw,
    x: int,
    y: int,
    w: int,
    h: int,
    playing: bool,
    font: ImageFont.ImageFont | ImageFont.FreeTypeFont,
) -> None:
    draw.rectangle([x, y, x + w, y + h], fill=0)
    cy = y + h // 2
    if playing:
        draw.polygon([(x + 16, cy - 8), (x + 16, cy + 8), (x + 30, cy)], fill=255)
        label = "PLAYING"
    else:
        draw.rectangle([x + 16, cy - 8, x + 21, cy + 8], fill=255)
        draw.rectangle([x + 25, cy - 8, x + 30, cy + 8], fill=255)
        label = "PAUSED"
    draw.text((x + 42, y + 10), label, fill=255, font=font)


def render_card_image(model: RenderModel, orient: str, fmt: str) -> Image.Image:
    """Render card in requested orientation (800x480 or 480x800) and format ('gray4' | 'mono')."""
    if orient not in ("landscape", "portrait"):
        raise ValueError(f"Unsupported orient: {orient}")
    if fmt not in ("gray4", "mono"):
        raise ValueError(f"Unsupported fmt: {fmt}")

    w, h = (800, 480) if orient == "landscape" else (480, 800)
    mid_gray = 85 if fmt == "gray4" else 0

    f_tag = _load_font(17, bold=False)
    f_album = _load_font(20, bold=False)
    f_artist = _load_font(23, bold=True)
    f_title = _load_font(34, bold=True)
    f_badge = _load_font(17, bold=True)
    f_small = _load_font(16, bold=False)

    cover_sz = 360
    cover = _build_cover_tile(model.cover_bytes, cover_sz, fmt)

    # Render typography and badges in pure B/W first, then threshold for razor-sharp e-ink edges.
    ui_layer = Image.new("L", (w, h), 255)
    ui_draw = ImageDraw.Draw(ui_layer)

    if orient == "landscape":
        cx, cy = 44, 60
        tx, tw = 438, 322
        ui_draw.text((tx, 52), f"PAPERCRATE · {model.shelf_label}", fill=0, font=f_tag)

        title = _truncate_text(ui_draw, model.track_title or model.album_name, f_title, tw)
        artist = _truncate_text(ui_draw, model.artist, f_artist, tw)
        album = _truncate_text(ui_draw, f"《{model.album_name}》" if model.album_name else "", f_album, tw)

        ui_draw.text((tx, 106), title, fill=0, font=f_title)
        ui_draw.text((tx, 162), artist, fill=0, font=f_artist)
        ui_draw.text((tx, 202), album, fill=0, font=f_album)

        _draw_status_badge(ui_draw, tx, 266, 160, 40, model.playing, f_badge)
        if model.track_count > 0:
            ui_draw.text((tx + 174, 276), f"TRK {model.track_index + 1}/{model.track_count}", fill=0, font=f_tag)

        visible = min(model.album_count, 10)
        for i in range(visible):
            dx = tx + i * 24
            if i == (model.album_index % max(1, visible)):
                ui_draw.rectangle([dx, 346, dx + 13, 359], fill=0)

        counter = f"{model.album_index + 1}/{max(1, model.album_count)}"
        ui_draw.text((tx, 396), f"{model.mode_label} · {counter}", fill=0, font=f_small)
    else:
        cx, cy = 60, 74
        tx, tw = 60, 360
        ui_draw.text((tx, 34), f"PAPERCRATE · {model.shelf_label}", fill=0, font=f_tag)
        ui_draw.text((352, 34), f"{model.album_index + 1}/{max(1, model.album_count)}", fill=0, font=f_tag)

        title = _truncate_text(ui_draw, model.track_title or model.album_name, f_title, tw)
        artist = _truncate_text(ui_draw, model.artist, f_artist, tw)
        album = _truncate_text(ui_draw, f"《{model.album_name}》" if model.album_name else "", f_album, tw)

        ui_draw.text((tx, 462), title, fill=0, font=f_title)
        ui_draw.text((tx, 518), artist, fill=0, font=f_artist)
        ui_draw.text((tx, 556), album, fill=0, font=f_album)

        _draw_status_badge(ui_draw, tx, 614, 160, 40, model.playing, f_badge)
        if model.track_count > 0:
            ui_draw.text((tx + 176, 624), f"TRK {model.track_index + 1}/{model.track_count}", fill=0, font=f_tag)

        visible = min(model.album_count, 10)
        for i in range(visible):
            dx = tx + i * 26
            if i == (model.album_index % max(1, visible)):
                ui_draw.rectangle([dx, 690, dx + 14, 704], fill=0)

        ui_draw.text((tx, 736), "横置自动播放 · 轻倾或滑动换碟", fill=0, font=f_small)

    canvas = ui_layer.point(lambda v: 0 if v < 155 else 255, mode="L")
    draw = ImageDraw.Draw(canvas)
    draw.rectangle([10, 10, w - 11, h - 11], outline=mid_gray, width=2)

    if orient == "landscape":
        draw.line([(438, 82), (760, 82)], fill=mid_gray, width=2)
        visible = min(model.album_count, 10)
        for i in range(visible):
            dx = 438 + i * 24
            if i != (model.album_index % max(1, visible)):
                draw.rectangle([dx, 346, dx + 13, 359], outline=mid_gray, width=2)
    else:
        visible = min(model.album_count, 10)
        for i in range(visible):
            dx = 60 + i * 26
            if i != (model.album_index % max(1, visible)):
                draw.rectangle([dx, 690, dx + 14, 704], outline=mid_gray, width=2)

    canvas.paste(cover, (cx, cy))
    draw.rectangle([cx - 1, cy - 1, cx + cover_sz, cy + cover_sz], outline=0, width=2)

    return _quantize_gray4_l(canvas) if fmt == "gray4" else canvas.convert("1", dither=Image.Dither.NONE).convert("L")


def render_bsp_payload(model: RenderModel, orient: str, fmt: str) -> bytes:
    img = render_card_image(model, orient=orient, fmt=fmt)
    bsp_img = orient_to_bsp(img, orient=orient)
    return pack_gray4_96k(bsp_img) if fmt == "gray4" else pack_mono_48k(bsp_img)
