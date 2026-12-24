import io

import pytest
from PIL import Image, ImageDraw

from papercrate.epd_renderer import (
    BSP_H,
    BSP_W,
    DEFAULT_PROFILE,
    GRAY4_BYTES,
    MONO_BYTES,
    PICO_GRAY16_BYTES,
    PICO_GRAY16_STRIDE,
    PICO_MONO_BYTES,
    PICO_MONO_STRIDE,
    PICO_PROFILE,
    PICO_WIRE_H,
    PICO_WIRE_W,
    NOW_PLAYING_LAYOUT,
    RenderModel,
    _JEWELCASE_LAYOUT,
    _battery_level_pct,
    _model_cache_key,
    _PICO_COVER_GAMMA_LUT,
    _build_cover_tile,
    _load_font,
    _lumi_gray8_to_gray4_level,
    clear_render_cache,
    orient_to_bsp,
    orient_to_wire,
    pack_gray16_pico,
    pack_gray4_96k,
    pack_mono_48k,
    pack_mono_wire,
    render_bsp_payload,
    render_card_image,
    validate_profile_format,
)


def test_landscape_rotation_matches_verified_hardware_mapping():
    # Landscape 800x480: (lx=0, ly=0) -> (bsp_x=479, bsp_y=0), (lx=0, ly=479) -> (bsp_x=0, bsp_y=0)
    img = Image.new("L", (800, 480), 255)
    img.putpixel((0, 0), 0)
    img.putpixel((0, 479), 85)

    bsp = orient_to_bsp(img, "landscape")
    assert bsp.size == (BSP_W, BSP_H)
    assert bsp.getpixel((479, 0)) == 0
    assert bsp.getpixel((0, 0)) == 85


def test_portrait_identity_mapping():
    img = Image.new("L", (480, 800), 255)
    img.putpixel((3, 7), 0)
    bsp = orient_to_bsp(img, "portrait")
    assert bsp.size == (BSP_W, BSP_H)
    assert bsp.getpixel((3, 7)) == 0


def test_pack_mono_msb_first_and_size():
    img = Image.new("L", (BSP_W, BSP_H), 255)
    img.putpixel((0, 0), 0)  # MSB of byte 0 -> 0x7F
    img.putpixel((7, 1), 0)  # LSB of byte 60 -> 0xFE

    raw = pack_mono_48k(img)
    assert len(raw) == MONO_BYTES
    assert raw[0] == 0x7F
    assert raw[60] == 0xFE
    assert raw[1] == 0xFF


def test_pack_gray4_msb_first_and_size():
    img = Image.new("L", (BSP_W, BSP_H), 255)  # level 3 -> 0xFF
    img.putpixel((0, 0), 0)    # level 0 -> bits 7..6 = 00
    img.putpixel((1, 0), 85)   # level 1 -> bits 5..4 = 01
    img.putpixel((2, 0), 170)  # level 2 -> bits 3..2 = 10
    img.putpixel((3, 0), 255)  # level 3 -> bits 1..0 = 11
    # Expected byte 0: 00_01_10_11 = 0x1B

    raw = pack_gray4_96k(img)
    assert len(raw) == GRAY4_BYTES
    assert raw[0] == 0x1B
    assert raw[1] == 0xFF


def test_render_bsp_payload_both_formats():
    model = RenderModel(
        shelf_label="私人唱片架",
        mode_label="ALBUM STREAM",
        album_name="Jay",
        track_title="可爱女人",
        artist="周杰伦",
        playing=True,
        album_index=0,
        album_count=3,
    )
    mono = render_bsp_payload(model, orient="landscape", fmt="mono")
    gray4 = render_bsp_payload(model, orient="portrait", fmt="gray4")
    assert len(mono) == MONO_BYTES
    assert len(gray4) == GRAY4_BYTES


def test_pico_orient_to_wire_matches_epdiy_inverted_portrait():
    # Landscape 1216x684 is identity
    land = Image.new("L", (PICO_WIRE_W, PICO_WIRE_H), 255)
    land.putpixel((0, 0), 0)
    land.putpixel((1215, 683), 85)
    wire_land = orient_to_wire(land, "landscape", profile=PICO_PROFILE)
    assert wire_land.size == (PICO_WIRE_W, PICO_WIRE_H)
    assert wire_land.getpixel((0, 0)) == 0
    assert wire_land.getpixel((1215, 683)) == 85

    # Portrait 684x1216 matches epdiy EPD_ROT_INVERTED_PORTRAIT:
    # wire_x = py, wire_y = 683 - px
    port = Image.new("L", (PICO_WIRE_H, PICO_WIRE_W), 255)
    port.putpixel((0, 0), 0)       # -> (0, 683)
    port.putpixel((683, 0), 34)    # -> (0, 0)
    port.putpixel((0, 1215), 68)   # -> (1215, 683)
    port.putpixel((683, 1215), 170)  # -> (1215, 0)
    wire_port = orient_to_wire(port, "portrait", profile=PICO_PROFILE)
    assert wire_port.size == (PICO_WIRE_W, PICO_WIRE_H)
    assert wire_port.getpixel((0, 683)) == 0
    assert wire_port.getpixel((0, 0)) == 34
    assert wire_port.getpixel((1215, 683)) == 68
    assert wire_port.getpixel((1215, 0)) == 170


def test_pico_pack_mono_and_gray16_nibble_order():
    # 1bpp MSB-first, stride 152, 103968 bytes
    mono_img = Image.new("L", (PICO_WIRE_W, PICO_WIRE_H), 255)
    mono_img.putpixel((0, 0), 0)  # MSB of byte 0 -> 0x7F
    mono_img.putpixel((7, 1), 0)  # LSB of row 1 byte 0 -> 0xFE
    mono_raw = pack_mono_wire(mono_img, profile=PICO_PROFILE)
    assert len(mono_raw) == PICO_MONO_BYTES
    assert mono_raw[0] == 0x7F
    assert mono_raw[PICO_MONO_STRIDE] == 0xFE
    assert mono_raw[1] == 0xFF

    # 4bpp gray16, stride 608, 415872 bytes:
    # even x in low nibble [3:0], odd x in high nibble [7:4], 0=black..15=white
    gray_img = Image.new("L", (PICO_WIRE_W, PICO_WIRE_H), 255)
    gray_img.putpixel((0, 0), 0 * 17)    # even x=0 -> low nibble 0x0
    gray_img.putpixel((1, 0), 10 * 17)   # odd  x=1 -> high nibble 0xA -> byte[0] = 0xA0
    gray_img.putpixel((2, 1), 3 * 17)    # even x=2 -> low nibble 0x3
    gray_img.putpixel((3, 1), 15 * 17)   # odd  x=3 -> high nibble 0xF -> byte[608+1] = 0xF3
    gray_raw = pack_gray16_pico(gray_img)
    assert len(gray_raw) == PICO_GRAY16_BYTES
    assert gray_raw[0] == 0xA0
    assert gray_raw[PICO_GRAY16_STRIDE + 1] == 0xF3
    assert gray_raw[1] == 0xFF


def test_pico_render_and_cache_isolation():
    clear_render_cache()
    model = RenderModel(
        album_name="范特西",
        track_title="爱在西元前",
        artist="周杰伦",
        playing=True,
        album_index=1,
        album_count=14,
        track_index=2,
        track_count=10,
        publish_time=1000483200000,
        battery_pct=None,
        ext_power=False,
    )
    img_land = render_card_image(model, orient="landscape", fmt="gray16", profile=PICO_PROFILE)
    assert img_land.size == (1216, 684)
    allowed_16 = {i * 17 for i in range(16)}
    assert set(img_land.getdata()).issubset(allowed_16)

    img_port = render_card_image(model, orient="portrait", fmt="gray16", profile=PICO_PROFILE)
    assert img_port.size == (684, 1216)
    assert set(img_port.getdata()).issubset(allowed_16)

    sticky_mono = render_bsp_payload(model, orient="portrait", fmt="mono", profile=DEFAULT_PROFILE)
    pico_mono = render_bsp_payload(model, orient="portrait", fmt="mono", profile=PICO_PROFILE)
    pico_gray = render_bsp_payload(model, orient="landscape", fmt="gray16", profile=PICO_PROFILE)
    assert len(sticky_mono) == MONO_BYTES
    assert len(pico_mono) == PICO_MONO_BYTES
    assert len(pico_gray) == PICO_GRAY16_BYTES


def test_profile_and_format_validation():
    with pytest.raises(ValueError):
        validate_profile_format("unknown-device-v1", "mono")
    with pytest.raises(ValueError):
        validate_profile_format(PICO_PROFILE, "gray4")
    with pytest.raises(ValueError):
        validate_profile_format(DEFAULT_PROFILE, "gray16")


def _solid_cover_png(gray_value: int) -> bytes:
    buf = io.BytesIO()
    Image.new("L", (64, 64), gray_value).save(buf, format="PNG")
    return buf.getvalue()


@pytest.mark.parametrize(
    ("profile_id", "orient", "fmt", "expected_len"),
    [
        (DEFAULT_PROFILE, "portrait", "gray4", GRAY4_BYTES),
        (DEFAULT_PROFILE, "portrait", "mono", MONO_BYTES),
        (PICO_PROFILE, "portrait", "gray16", PICO_GRAY16_BYTES),
        (PICO_PROFILE, "portrait", "mono", PICO_MONO_BYTES),
    ],
)
def test_jewelcase_cover_both_devices_and_black_white_borders(
    profile_id: str,
    orient: str,
    fmt: str,
    expected_len: int,
):
    black_cover = _solid_cover_png(0)
    white_cover = _solid_cover_png(255)
    spec = _JEWELCASE_LAYOUT[(profile_id, orient)]
    case_w = spec.tray_w + spec.art_sz + spec.pad_r
    case_h = spec.art_sz + spec.pad_tb * 2
    art_x = spec.cx + spec.tray_w
    art_y = spec.cy + spec.pad_tb

    m_black = RenderModel(album_name="Black", track_title="Night", artist="A", cover_bytes=black_cover)
    m_white = RenderModel(album_name="White", track_title="Day", artist="B", cover_bytes=white_cover)

    img_black = render_card_image(m_black, orient=orient, fmt=fmt, profile=profile_id)
    img_white = render_card_image(m_white, orient=orient, fmt=fmt, profile=profile_id)

    if fmt == "gray16":
        allowed = {i * 17 for i in range(16)}
    elif fmt == "gray4":
        allowed = {0, 85, 170, 255}
    else:
        allowed = {0, 255}
    assert set(img_black.tobytes()).issubset(allowed)
    assert set(img_white.tobytes()).issubset(allowed)

    # Pure-white outer stage corner stays clean white
    assert img_black.getpixel((1, 1)) == 255
    assert img_white.getpixel((1, 1)) == 255

    # Left CD ribbed spine tray contains molded horizontal rib transitions (dark and light pixels)
    rib_x = spec.cx + spec.tray_w // 2
    tray_col = [img_black.getpixel((rib_x, y)) for y in range(spec.cy + 12, spec.cy + case_h - 12)]
    assert min(tray_col) < max(tray_col)

    # Extruded bottom and right acrylic thickness walls contain multi-tone refraction bands
    bot_wall = [img_black.getpixel((spec.cx + 40, y)) for y in range(spec.cy + case_h, spec.cy + case_h + spec.ext_b)]
    right_wall = [img_black.getpixel((x, spec.cy + 40)) for x in range(spec.cx + case_w, spec.cx + case_w + spec.ext_r)]
    assert min(bot_wall) <= 85 and max(bot_wall) >= 238
    assert min(right_wall) <= 85 and max(right_wall) >= 238

    # White cover keeps crisp inner keyline inside the recessed acrylic lid
    expected_keyline = 153 if fmt == "gray16" else (170 if fmt == "gray4" else 0)
    assert img_white.getpixel((art_x, art_y + 30)) == expected_keyline
    assert img_white.getpixel((art_x + spec.art_sz - 1, art_y + 30)) == expected_keyline

    # Deep drop shadow region below/right of the extruded case reaches dark values
    shadow_band = img_black.crop(
        (spec.cx + 30, spec.cy + case_h + spec.ext_b + 1, spec.cx + case_w + spec.ext_r + 8, spec.cy + case_h + spec.ext_b + 10)
    )
    shadow_threshold = 85 if fmt != "mono" else 0
    assert any(px <= shadow_threshold for px in shadow_band.tobytes())

    # Wire payload sizes remain unchanged
    assert len(render_bsp_payload(m_black, orient=orient, fmt=fmt, profile=profile_id)) == expected_len
    assert len(render_bsp_payload(m_white, orient=orient, fmt=fmt, profile=profile_id)) == expected_len


@pytest.mark.parametrize(
    ("profile_id", "fmt", "allowed"),
    [
        (DEFAULT_PROFILE, "gray4", {0, 85, 170, 255}),
        (PICO_PROFILE, "gray16", {i * 17 for i in range(16)}),
    ],
)
@pytest.mark.parametrize("orient", ["landscape", "portrait"])
def test_bilingual_render_and_cache_separation(profile_id: str, fmt: str, allowed: set[int], orient: str):
    clear_render_cache()
    base = dict(
        album_name="Michael Jackson's This Is It",
        track_title="This Is It",
        artist="Michael Jackson",
        playing=True,
        album_index=1,
        album_count=17,
        track_index=0,
        track_count=20,
        publish_time=1256515200000,
        battery_pct=59,
        ext_power=True,
    )
    m_zh = RenderModel(**base, language="zh")
    m_en = RenderModel(**base, language="en")

    img_zh = render_card_image(m_zh, orient=orient, fmt=fmt, profile=profile_id)
    img_en = render_card_image(m_en, orient=orient, fmt=fmt, profile=profile_id)
    assert set(img_zh.tobytes()).issubset(allowed)
    assert set(img_en.tobytes()).issubset(allowed)

    # Cache keys always isolate languages; the Sticky landscape shelf carries no language-dependent text.
    assert _model_cache_key(m_zh, orient, fmt, profile=profile_id) != _model_cache_key(m_en, orient, fmt, profile=profile_id)
    raw_zh = render_bsp_payload(m_zh, orient=orient, fmt=fmt, profile=profile_id)
    raw_en = render_bsp_payload(m_en, orient=orient, fmt=fmt, profile=profile_id)
    if orient != "landscape":
        assert raw_zh != raw_en


def test_pico_lumi_quantization_and_pack():
    for v in range(14):
        assert _lumi_gray8_to_gray4_level(v) == 0
    assert _lumi_gray8_to_gray4_level(14) == 1
    assert _lumi_gray8_to_gray4_level(25) == 1
    assert _lumi_gray8_to_gray4_level(26) == 2
    assert _lumi_gray8_to_gray4_level(247) == 15
    assert _lumi_gray8_to_gray4_level(255) == 15
    for k in range(16):
        assert _lumi_gray8_to_gray4_level(k * 17) == k

    # Unbiased rounding + deep-black crush in pack_gray16_pico:
    # (0, 0)=13 -> 0, (1, 0)=14 -> 1 => byte 0 = 0x10
    # (2, 0)=26 -> 2, (3, 0)=250 -> 15 => byte 1 = 0xF2
    img = Image.new("L", (PICO_WIRE_W, PICO_WIRE_H), 255)
    img.putpixel((0, 0), 13)
    img.putpixel((1, 0), 14)
    img.putpixel((2, 0), 26)
    img.putpixel((3, 0), 250)
    raw = pack_gray16_pico(img)
    assert raw[0] == 0x10
    assert raw[1] == 0xF2


def test_pico_cover_gamma_and_ui_antialiasing():
    assert _PICO_COVER_GAMMA_LUT[0] == 0
    assert _PICO_COVER_GAMMA_LUT[255] == 255
    assert _PICO_COVER_GAMMA_LUT[50] > 50

    # Gradient cover verifies tone lift while preserving 16-level grid
    grad = Image.new("L", (64, 64))
    for y in range(64):
        for x in range(64):
            grad.putpixel((x, y), int((x / 63.0) * 255))
    buf = io.BytesIO()
    grad.save(buf, format="PNG")
    tile = _build_cover_tile(buf.getvalue(), 128, "gray16", acrylic_sheen=False)
    allowed_16 = {i * 17 for i in range(16)}
    assert set(tile.getdata()).issubset(allowed_16)
    assert len(set(tile.getdata())) >= 12

    model = RenderModel(
        album_name="范特西 Fantasy",
        track_title="爱在西元前",
        artist="周杰伦 Jay Chou",
        playing=True,
        album_index=0,
        album_count=10,
        track_index=1,
        track_count=10,
        battery_pct=88,
        ext_power=False,
    )
    img_g16 = render_card_image(model, orient="portrait", fmt="gray16", profile=PICO_PROFILE)
    # Now-playing title block on white background uses intermediate AA gray levels
    text_crop = img_g16.crop((34, 764, 650, 1080))
    text_levels = set(text_crop.getdata())
    assert 0 in text_levels and 255 in text_levels
    assert len(text_levels - {0, 255}) > 0

    # Mono stays strictly 1-bit {0, 255}
    img_mono = render_card_image(model, orient="landscape", fmt="mono", profile=PICO_PROFILE)
    assert set(img_mono.getdata()).issubset({0, 255})


def test_pico_clean_white_margin_and_no_cover_sheen():
    clear_render_cache()
    dark_cover = _solid_cover_png(64)
    spec = _JEWELCASE_LAYOUT[(PICO_PROFILE, "portrait")]
    case_w = spec.tray_w + spec.art_sz + spec.pad_r
    case_h = spec.art_sz + spec.pad_tb * 2
    art_x = spec.cx + spec.tray_w
    art_y = spec.cy + spec.pad_tb

    model = RenderModel(
        album_name="Dark Cover",
        track_title="Clean White",
        artist="Tester",
        cover_bytes=dark_cover,
    )
    img = render_card_image(model, orient="portrait", fmt="gray16", profile=PICO_PROFILE)

    # Interior cover pixels away from retaining tabs have no diagonal acrylic sheen stripe
    diag_band = img.crop((art_x + 40, art_y + 40, art_x + 140, art_y + 140))
    lower_right = img.crop((art_x + 280, art_y + 280, art_x + 380, art_y + 380))
    assert set(diag_band.getdata()) == set(lower_right.getdata())

    # Margins >= 16px outside the extruded CD case remain strictly pure white {255}
    # (the now-playing title starts at NOW_PLAYING_LAYOUT.title_y, just below the case)
    bottom_margin = img.crop(
        (0, spec.cy + case_h + spec.ext_b + 16, spec.stage_w, NOW_PLAYING_LAYOUT[PICO_PROFILE].title_y)
    )
    right_margin = img.crop((spec.cx + case_w + spec.ext_r + 16, 0, spec.stage_w, spec.stage_h))
    assert set(bottom_margin.getdata()) == {255}
    assert set(right_margin.getdata()) == {255}


@pytest.mark.parametrize(
    ("fmt", "expected_len", "allowed"),
    [
        ("gray4", GRAY4_BYTES, {0, 85, 170, 255}),
        ("mono", MONO_BYTES, {0, 255}),
    ],
)
def test_sticky_landscape_coverflow_gray4_and_mono(fmt: str, expected_len: int, allowed: set[int]):
    clear_render_cache()
    black_cover = _solid_cover_png(0)
    white_cover = _solid_cover_png(255)
    mid_cover = _solid_cover_png(110)

    # Full 5-album Cover Flow shelf
    m_full = RenderModel(
        album_name="Jay",
        track_title="可爱女人",
        artist="周杰伦",
        album_index=0,
        album_count=5,
        track_count=10,
        publish_time=973526400000,
        battery_pct=88,
        ext_power=False,
        cover_bytes=black_cover,
        prev_covers=(mid_cover, white_cover),
        next_covers=(mid_cover, black_cover),
        language="zh",
    )
    img_full = render_card_image(m_full, orient="landscape", fmt=fmt)
    assert img_full.size == (800, 480)
    assert set(img_full.tobytes()).issubset(allowed)
    assert len(render_bsp_payload(m_full, orient="landscape", fmt=fmt)) == expected_len

    # Pure-white outer corner stays clean white; no shelf title / album counter header
    assert img_full.getpixel((1, 1)) == 255
    assert set(img_full.crop((0, 0, 740, 40)).getdata()) == {255}
    # Battery glyph without percentage in the top-right corner
    assert any(px == 0 for px in img_full.crop((740, 12, 780, 34)).tobytes())
    # No bottom black status bar, release/track summary, or shelf scrubber below the artist line
    assert set(img_full.crop((0, 462, 800, 480)).getdata()) == {255}

    # Enlarged center cover (x=250..549, y=40..339) has crisp 1px black border even for solid white cover
    m_white = RenderModel(
        album_name="White Album",
        artist="Tester",
        album_index=4,
        album_count=5,
        cover_bytes=white_cover,
        prev_covers=(black_cover, mid_cover),
        next_covers=(black_cover, mid_cover),
    )
    img_white = render_card_image(m_white, orient="landscape", fmt=fmt)
    assert img_white.getpixel((250, 190)) == 0
    assert img_white.getpixel((549, 190)) == 0
    assert img_white.getpixel((400, 40)) == 0

    # Left & right tilted wing regions contain non-white wing pixels when neighbors present
    left_wing = img_full.crop((40, 140, 240, 260))
    right_wing = img_full.crop((560, 140, 760, 260))
    assert any(px < 255 for px in left_wing.tobytes())
    assert any(px < 255 for px in right_wing.tobytes())

    # Single-album crate leaves wing regions clean white
    m_single = RenderModel(
        album_name="Solo",
        artist="Artist",
        album_index=0,
        album_count=1,
        cover_bytes=black_cover,
        prev_covers=(),
        next_covers=(),
    )
    img_single = render_card_image(m_single, orient="landscape", fmt=fmt)
    assert set(img_single.crop((20, 100, 240, 320)).getdata()) == {255}
    assert set(img_single.crop((560, 100, 780, 320)).getdata()) == {255}

    # Reflection below center dark cover has non-white pixels and fades completely to white before the title
    refl_crop = img_full.crop((300, 344, 500, 360))
    assert any(px < 255 for px in refl_crop.tobytes())
    fade_end = img_full.crop((280, 378, 520, 386))
    assert set(fade_end.getdata()) == {255}


def test_sticky_landscape_coverflow_cache_key_includes_neighbors():
    clear_render_cache()
    c_black = _solid_cover_png(0)
    c_mid = _solid_cover_png(128)
    m1 = RenderModel(
        album_name="Test",
        artist="A",
        album_index=1,
        album_count=5,
        cover_bytes=c_black,
        prev_covers=(c_black,),
        next_covers=(c_black,),
    )
    m2 = RenderModel(
        album_name="Test",
        artist="A",
        album_index=1,
        album_count=5,
        cover_bytes=c_black,
        prev_covers=(c_mid,),
        next_covers=(c_black,),
    )
    m3 = RenderModel(
        album_name="Test",
        artist="A",
        album_index=1,
        album_count=5,
        cover_bytes=c_black,
        prev_covers=(),
        next_covers=(),
    )
    p1 = render_bsp_payload(m1, orient="landscape", fmt="gray4")
    p2 = render_bsp_payload(m2, orient="landscape", fmt="gray4")
    p3 = render_bsp_payload(m3, orient="landscape", fmt="gray4")
    assert p1 != p2
    assert p1 != p3
    assert p2 != p3


@pytest.mark.parametrize("lang", ["zh", "en"])
def test_sticky_landscape_coverflow_bilingual(lang: str):
    c_dark = _solid_cover_png(48)
    model = RenderModel(
        album_name="失忆年代：被遗忘的一把手术刀与漫长的夜" if lang == "zh" else "The Dark Side of the Moon (50th Anniversary)",
        artist="梁翘柏 Kubert Leung" if lang == "zh" else "Pink Floyd",
        album_index=2,
        album_count=12,
        track_count=11,
        publish_time=1262275200000,
        battery_pct=64,
        ext_power=True,
        cover_bytes=c_dark,
        prev_covers=(_solid_cover_png(120), _solid_cover_png(200)),
        next_covers=(_solid_cover_png(90), _solid_cover_png(180)),
        language=lang,
    )
    img = render_card_image(model, orient="landscape", fmt="gray4")
    assert img.size == (800, 480)
    assert set(img.tobytes()).issubset({0, 85, 170, 255})
    # Header band stays empty; centered title/artist area (y=388..460) renders dark ink pixels
    assert set(img.crop((0, 0, 740, 40)).getdata()) == {255}
    assert any(px == 0 for px in img.crop((80, 388, 720, 460)).tobytes())


@pytest.mark.parametrize("pct,expected", [(0, 20), (20, 20), (21, 40), (60, 60), (61, 80), (81, 100), (100, 100)])
def test_sticky_battery_level_snaps_to_five_steps(pct, expected):
    assert _battery_level_pct(pct) == expected


def test_sticky_battery_drift_within_level_renders_identical_frame():
    def frame(pct):
        m = RenderModel(album_name="A", artist="B", battery_pct=pct, ext_power=True, language="zh")
        return render_bsp_payload(m, orient="landscape", fmt="mono", profile=DEFAULT_PROFILE)

    assert frame(62) == frame(79)
    assert frame(79) != frame(81)


@pytest.mark.parametrize(
    ("fmt", "allowed"),
    [
        ("gray16", {i * 17 for i in range(16)}),
        ("mono", {0, 255}),
    ],
)
def test_pico_landscape_coverflow_shelf(fmt: str, allowed: set[int]):
    clear_render_cache()
    black_cover = _solid_cover_png(0)
    white_cover = _solid_cover_png(255)
    mid_cover = _solid_cover_png(110)
    m_full = RenderModel(
        album_name="Jay",
        artist="周杰伦",
        album_index=2,
        album_count=5,
        battery_pct=88,
        ext_power=False,
        cover_bytes=black_cover,
        prev_covers=(mid_cover, white_cover),
        next_covers=(mid_cover, black_cover),
        language="zh",
    )
    img = render_card_image(m_full, orient="landscape", fmt=fmt, profile=PICO_PROFILE)
    assert img.size == (1216, 684)
    assert set(img.tobytes()).issubset(allowed)

    # No header labels; battery glyph (no percentage) in the top-right corner
    assert set(img.crop((0, 0, 1120, 50)).getdata()) == {255}
    assert any(px == 0 for px in img.crop((1130, 18, 1190, 52)).tobytes())
    # No bottom black status bar
    assert set(img.crop((0, 664, 1216, 684)).getdata()) == {255}
    # Hero sleeve (x=394..821, y=57..484) keeps a crisp black frame
    assert img.getpixel((394, 270)) == 0
    assert img.getpixel((821, 270)) == 0
    # Both wing pairs render perspective sleeves
    assert any(px < 255 for px in img.crop((80, 160, 380, 380)).tobytes())
    assert any(px < 255 for px in img.crop((836, 160, 1136, 380)).tobytes())
    # Centered album title / artist below the stage
    assert any(px == 0 for px in img.crop((150, 550, 1066, 660)).tobytes())

    m_single = RenderModel(album_name="Solo", artist="A", album_count=1, cover_bytes=black_cover)
    img_single = render_card_image(m_single, orient="landscape", fmt=fmt, profile=PICO_PROFILE)
    assert set(img_single.crop((30, 100, 370, 450)).getdata()) == {255}
    assert set(img_single.crop((846, 100, 1186, 450)).getdata()) == {255}


@pytest.mark.parametrize("orient", ["landscape", "portrait"])
def test_pico_battery_drift_within_level_renders_identical_frame(orient: str):
    def frame(pct):
        m = RenderModel(album_name="A", artist="B", battery_pct=pct, ext_power=True, language="zh")
        return render_bsp_payload(m, orient=orient, fmt="mono", profile=PICO_PROFILE)

    assert frame(62) == frame(79)
    assert frame(79) != frame(81)


_NP_CASES = [(DEFAULT_PROFILE, "gray4", {0, 85, 170, 255}), (PICO_PROFILE, "gray16", None)]


def _np_model(**kw) -> RenderModel:
    base = dict(
        album_name="1989 (Deluxe)", track_title="Shake It Off", artist="Taylor Swift", playing=True,
        album_index=2, album_count=14, track_index=5, track_count=19, battery_pct=86, ext_power=False,
        up_next=("I Wish You Would", "Bad Blood", "Wildest Dreams"),
    )
    base.update(kw)
    return RenderModel(**base)


@pytest.mark.parametrize(("profile_id", "fmt", "levels"), _NP_CASES)
def test_now_playing_layout_regions(profile_id: str, fmt: str, levels: set[int] | None):
    lay = NOW_PLAYING_LAYOUT[profile_id]
    img = render_card_image(_np_model(), orient="portrait", fmt=fmt, profile=profile_id)
    assert img.size == (lay.w, lay.h)
    if levels is not None:
        assert set(img.getdata()).issubset(levels)
    # Information block flows top-down and never collides with the bottom-anchored controls.
    assert lay.list_top + lay.rows * lay.row_h < lay.bar_y < lay.cap_y < lay.ctrl_top
    assert lay.ctrl_top + lay.ctrl_h < lay.h
    # Title, Up Next header and first row carry ink; the flexible gap above the progress bar is blank.
    assert 0 in set(img.crop((lay.s(24), lay.title_y, lay.w // 2, lay.sub_y)).getdata())
    assert 0 in set(img.crop((lay.s(24), lay.header_y, lay.w // 2, lay.list_top)).getdata())
    assert 0 in set(img.crop((lay.s(60), lay.list_top, lay.w, lay.list_top + lay.row_h)).getdata())
    gap = img.crop((0, lay.list_top + lay.rows * lay.row_h + 2, lay.w, lay.bar_y - 2))
    assert set(gap.getdata()) == {255}
    # No bottom bar / hint line: the strip under the transport row stays white.
    assert set(img.crop((0, lay.ctrl_top + lay.ctrl_h + 4, lay.w, lay.h)).getdata()) == {255}


@pytest.mark.parametrize(("profile_id", "fmt", "levels"), _NP_CASES)
def test_now_playing_centre_glyph_tracks_playing_state(profile_id: str, fmt: str, levels: set[int] | None):
    lay = NOW_PLAYING_LAYOUT[profile_id]
    tx = lay.s(24)
    cx = tx + int((lay.w - 2 * tx) * 0.5)
    cy = lay.ctrl_top + lay.ctrl_h // 2
    u = lay.s(22)
    bar_x = cx - int(u * 0.25) - int(u * 0.55) // 2  # middle of the left pause bar

    playing = render_card_image(_np_model(playing=True), orient="portrait", fmt=fmt, profile=profile_id)
    assert playing.getpixel((cx, cy)) == 255       # gap between the two pause bars
    assert playing.getpixel((bar_x, cy)) == 0

    paused = render_card_image(_np_model(playing=False), orient="portrait", fmt=fmt, profile=profile_id)
    assert paused.getpixel((cx, cy)) == 0          # solid play triangle


@pytest.mark.parametrize(("profile_id", "fmt", "levels"), _NP_CASES)
def test_now_playing_hides_up_next_when_empty(profile_id: str, fmt: str, levels: set[int] | None):
    lay = NOW_PLAYING_LAYOUT[profile_id]
    img = render_card_image(_np_model(up_next=()), orient="portrait", fmt=fmt, profile=profile_id)
    assert set(img.crop((0, lay.header_y, lay.w, lay.bar_y - 2)).getdata()) == {255}


@pytest.mark.parametrize(("profile_id", "fmt", "levels"), _NP_CASES)
def test_now_playing_shows_three_unnumbered_up_next_rows(profile_id: str, fmt: str, levels: set[int] | None):
    lay = NOW_PLAYING_LAYOUT[profile_id]
    assert lay.rows == 3
    img = render_card_image(_np_model(), orient="portrait", fmt=fmt, profile=profile_id)
    for row in range(lay.rows):
        top = lay.list_top + row * lay.row_h
        assert 0 in set(img.crop((lay.s(24), top + 1, lay.w, top + lay.row_h)).getdata())
    # Same titles at another album position: the list is identical because rows carry no track number.
    moved = render_card_image(_np_model(track_index=11), orient="portrait", fmt=fmt, profile=profile_id)
    box = (0, lay.list_top, lay.w, lay.bar_y - 2)
    assert img.crop(box).tobytes() == moved.crop(box).tobytes()


@pytest.mark.parametrize(("profile_id", "fmt", "levels"), _NP_CASES)
def test_now_playing_artist_line_has_solid_black_strokes(profile_id: str, fmt: str, levels: set[int] | None):
    lay = NOW_PLAYING_LAYOUT[profile_id]
    img = render_card_image(_np_model(), orient="portrait", fmt=fmt, profile=profile_id)
    assert 0 in set(img.crop((lay.s(24), lay.sub_y, lay.w, lay.header_y)).getdata())


@pytest.mark.parametrize("orient", ["portrait", "landscape"])
@pytest.mark.parametrize(("profile_id", "fmt", "levels"), _NP_CASES)
def test_japanese_punctuation_renders_with_available_glyphs(
    profile_id: str, fmt: str, levels: set[int] | None, orient: str
):
    def frame(dot: str, wave: str) -> bytes:
        text = f"ラヴ{dot}ミー{wave}"
        model = _np_model(track_title=text, album_name=f"A{text}", artist=text, up_next=(text,))
        return render_card_image(model, orient=orient, fmt=fmt, profile=profile_id).tobytes()

    expected = frame("\u00b7", "\uff5e")
    assert frame("\u30fb", "\u301c") == expected
    assert frame("\uff65", "\u301c") == expected


@pytest.mark.parametrize("profile_id", [DEFAULT_PROFILE, PICO_PROFILE])
def test_now_playing_mono_is_binary(profile_id: str):
    lay = NOW_PLAYING_LAYOUT[profile_id]
    img = render_card_image(_np_model(language="en"), orient="portrait", fmt="mono", profile=profile_id)
    assert img.size == (lay.w, lay.h)
    assert set(img.getdata()).issubset({0, 255})


def test_now_playing_up_next_changes_cache_key():
    a = _model_cache_key(_np_model(), "portrait", "gray4")
    b = _model_cache_key(_np_model(up_next=("Other",)), "portrait", "gray4")
    assert a != b


def test_now_playing_battery_corner_and_white_top_band():
    img = render_card_image(_np_model(), orient="portrait", fmt="gray4")
    assert any(px == 0 for px in img.crop((420, 18, 460, 40)).tobytes())
    assert set(img.crop((0, 0, 400, 20)).getdata()) == {255}
    pico = render_card_image(_np_model(battery_pct=50), orient="portrait", fmt="gray16", profile=PICO_PROFILE)
    assert any(px == 0 for px in pico.crop((590, 26, 655, 60)).tobytes())
