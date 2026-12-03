#!/usr/bin/env python3
"""Convert an album cover into 4-level grayscale (2-bpp) and 1-bit Floyd-Steinberg dithered EPD previews."""

import argparse
from pathlib import Path
from PIL import Image, ImageDraw, ImageEnhance, ImageFont, ImageOps


EPD_W = 800
EPD_H = 480
COVER_SIZE = 380

FONT_CANDIDATES = [
    "/System/Library/Fonts/Hiragino Sans GB.ttc",
    "/System/Library/Fonts/STHeiti Medium.ttc",
    "/System/Library/Fonts/PingFang.ttc",
]


def load_font(size: int) -> ImageFont.ImageFont | ImageFont.FreeTypeFont:
    for path in FONT_CANDIDATES:
        if Path(path).exists():
            try:
                return ImageFont.truetype(path, size=size)
            except OSError:
                continue
    return ImageFont.load_default()


def quantize_gray4(img: Image.Image) -> Image.Image:
    """Quantize L-mode image to 4 evenly spaced e-paper gray levels: 0, 85, 170, 255."""
    lut = []
    for v in range(256):
        level = min(3, (v * 4) // 256)
        lut.append(level * 85)
    return img.point(lut, mode="L")


def make_landscape_mockup(cover_img: Image.Image, title: str, artist: str, album: str, mode: str) -> Image.Image:
    canvas = Image.new("L", (EPD_W, EPD_H), 255)
    draw = ImageDraw.Draw(canvas)

    # Center-crop square cover and boost contrast slightly for e-paper clarity
    sq = ImageOps.fit(cover_img.convert("L"), (COVER_SIZE, COVER_SIZE), method=Image.Resampling.LANCZOS)
    sq = ImageEnhance.Contrast(sq).enhance(1.15)

    if mode == "gray4":
        rendered_cover = quantize_gray4(sq)
    elif mode == "mono_fs":
        rendered_cover = sq.convert("1", dither=Image.Dither.FLOYDSTEINBERG).convert("L")
    else:
        raise ValueError(f"Unknown mode: {mode}")

    pad = (EPD_H - COVER_SIZE) // 2
    canvas.paste(rendered_cover, (pad, pad))
    draw.rectangle([pad - 1, pad - 1, pad + COVER_SIZE, pad + COVER_SIZE], outline=0, width=2)

    text_x = pad + COVER_SIZE + 36
    font_sm = load_font(16)
    font_md = load_font(22)
    font_lg = load_font(28)
    draw.text((text_x, 76), "PAPERCRATE // SHELF PREVIEW", fill=0, font=font_sm)
    draw.line([(text_x, 108), (EPD_W - 40, 108)], fill=85 if mode == "gray4" else 0, width=2)
    draw.text((text_x, 144), title, fill=0, font=font_lg)
    draw.text((text_x, 196), f"Artist: {artist}", fill=85 if mode == "gray4" else 0, font=font_md)
    draw.text((text_x, 236), f"Album:  {album}", fill=85 if mode == "gray4" else 0, font=font_md)
    draw.text((text_x, 384), f"Mode: {mode} ({EPD_W}x{EPD_H})", fill=0, font=font_sm)
    return canvas


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate EPD 4-gray and 1-bit cover previews")
    parser.add_argument("input", type=Path, help="Input cover image path")
    parser.add_argument("--out-dir", type=Path, default=Path("mac-bridge/poc/poc_output"))
    parser.add_argument("--title", default="Sample Track")
    parser.add_argument("--artist", default="Sample Artist")
    parser.add_argument("--album", default="Sample Album")
    args = parser.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    src = Image.open(args.input)

    gray4_img = make_landscape_mockup(src, args.title, args.artist, args.album, "gray4")
    mono_img = make_landscape_mockup(src, args.title, args.artist, args.album, "mono_fs")

    gray4_path = args.out_dir / f"{args.input.stem}_gray4_800x480.png"
    mono_path = args.out_dir / f"{args.input.stem}_mono_fs_800x480.png"
    gray4_img.save(gray4_path)
    mono_img.save(mono_path)
    print(f"Generated: {gray4_path}")
    print(f"Generated: {mono_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
