from __future__ import annotations

import io
from dataclasses import dataclass
from pathlib import Path
from PIL import Image, ImageDraw, ImageEnhance, ImageFont, ImageOps

BSP_W = 480
BSP_H = 800
MONO_BYTES = (BSP_W // 8) * BSP_H   # 48000
GRAY4_BYTES = (BSP_W // 4) * BSP_H  # 96000

FONT_CANDIDATES = (
    "/System/Library/Fonts/Hiragino Sans GB.ttc",
    "/System/Library/Fonts/STHeiti Medium.ttc",
    "/System/Library/Fonts/PingFang.ttc",
)


def _load_font(size: int) -> ImageFont.ImageFont | ImageFont.FreeTypeFont:
    for p in FONT_CANDIDATES:
        if Path(p).exists():
            try:
                return ImageFont.truetype(p, size=size)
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
            sq = ImageEnhance.Contrast(sq).enhance(1.15)
            if fmt == "mono":
                return sq.convert("1", dither=Image.Dither.FLOYDSTEINBERG).convert("L")
            return _quantize_gray4_l(sq)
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
    return tile if fmt == "gray4" else tile.convert("1", dither=Image.Dither.NONE).convert("L")


def render_card_image(model: RenderModel, orient: str, fmt: str) -> Image.Image:
    """Render card in requested orientation (800x480 or 480x800) and format ('gray4' | 'mono')."""
    if orient not in ("landscape", "portrait"):
        raise ValueError(f"Unsupported orient: {orient}")
    if fmt not in ("gray4", "mono"):
        raise ValueError(f"Unsupported fmt: {fmt}")

    w, h = (800, 480) if orient == "landscape" else (480, 800)
    canvas = Image.new("L", (w, h), 255)
    draw = ImageDraw.Draw(canvas)

    mid_gray = 85 if fmt == "gray4" else 0
    soft_gray = 170 if fmt == "gray4" else 0

    f_tag = _load_font(16)
    f_sub = _load_font(22)
    f_title = _load_font(30)
    f_small = _load_font(15)

    cover_sz = 360
    cover = _build_cover_tile(model.cover_bytes, cover_sz, fmt)

    draw.rectangle([10, 10, w - 11, h - 11], outline=soft_gray, width=2)

    if orient == "landscape":
        cx, cy = 44, 60
        canvas.paste(cover, (cx, cy))
        draw.rectangle([cx - 1, cy - 1, cx + cover_sz, cy + cover_sz], outline=0, width=2)

        tx = 440
        tw = 320
        draw.text((tx, 54), f"PAPERCRATE · {model.shelf_label}", fill=mid_gray, font=f_tag)
        draw.line([(tx, 84), (tx + tw, 84)], fill=soft_gray, width=2)

        title = _truncate_text(draw, model.track_title or model.album_name, f_title, tw)
        artist = _truncate_text(draw, model.artist, f_sub, tw)
        album = _truncate_text(draw, f"《{model.album_name}》" if model.album_name else "", f_sub, tw)

        draw.text((tx, 114), title, fill=0, font=f_title)
        draw.text((tx, 168), artist, fill=mid_gray, font=f_sub)
        draw.text((tx, 206), album, fill=mid_gray, font=f_sub)

        badge = "▶ PLAYING" if model.playing else "❚❚ PAUSED"
        draw.rectangle([tx, 274, tx + 178, 314], fill=0)
        draw.text((tx + 16, 284), badge, fill=255, font=f_tag)
        if model.track_count > 0:
            draw.text((tx + 194, 284), f"TRK {model.track_index + 1}/{model.track_count}", fill=mid_gray, font=f_tag)

        # Shelf dots
        visible = min(model.album_count, 10)
        for i in range(visible):
            dx = tx + i * 24
            if i == (model.album_index % max(1, visible)):
                draw.rectangle([dx, 354, dx + 13, 367], fill=0)
            else:
                draw.rectangle([dx, 354, dx + 13, 367], outline=mid_gray, width=2)

        counter = f"{model.album_index + 1}/{max(1, model.album_count)}"
        draw.text((tx, 404), f"{model.mode_label} · {counter}", fill=mid_gray, font=f_small)
    else:
        cx, cy = 60, 74
        draw.text((60, 34), f"PAPERCRATE · {model.shelf_label}", fill=mid_gray, font=f_tag)
        draw.text((346, 34), f"{model.album_index + 1}/{max(1, model.album_count)}", fill=mid_gray, font=f_tag)

        canvas.paste(cover, (cx, cy))
        draw.rectangle([cx - 1, cy - 1, cx + cover_sz, cy + cover_sz], outline=0, width=2)

        tx, tw = 60, 360
        title = _truncate_text(draw, model.track_title or model.album_name, f_title, tw)
        artist = _truncate_text(draw, model.artist, f_sub, tw)
        album = _truncate_text(draw, f"《{model.album_name}》" if model.album_name else "", f_sub, tw)

        draw.text((tx, 466), title, fill=0, font=f_title)
        draw.text((tx, 518), artist, fill=mid_gray, font=f_sub)
        draw.text((tx, 554), album, fill=mid_gray, font=f_sub)

        badge = "▶ PLAYING" if model.playing else "❚❚ PAUSED"
        draw.rectangle([tx, 616, tx + 186, 656], fill=0)
        draw.text((tx + 18, 626), badge, fill=255, font=f_tag)

        visible = min(model.album_count, 10)
        for i in range(visible):
            dx = tx + i * 26
            if i == (model.album_index % max(1, visible)):
                draw.rectangle([dx, 692, dx + 14, 706], fill=0)
            else:
                draw.rectangle([dx, 692, dx + 14, 706], outline=mid_gray, width=2)

        draw.text((tx, 738), "横置自动播放 · 轻倾或滑动换碟", fill=mid_gray, font=f_small)

    return _quantize_gray4_l(canvas) if fmt == "gray4" else canvas.convert("1", dither=Image.Dither.NONE).convert("L")


def render_bsp_payload(model: RenderModel, orient: str, fmt: str) -> bytes:
    img = render_card_image(model, orient=orient, fmt=fmt)
    bsp_img = orient_to_bsp(img, orient=orient)
    return pack_gray4_96k(bsp_img) if fmt == "gray4" else pack_mono_48k(bsp_img)
