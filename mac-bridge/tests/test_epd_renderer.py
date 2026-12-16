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
    RenderModel,
    _JEWELCASE_LAYOUT,
    _PICO_COVER_GAMMA_LUT,
    _build_cover_tile,
    _draw_cjk_aligned_text,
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


def test_render_card_crisp_gray4_and_vector_badge():
    for playing in (False, True):
        model = RenderModel(
            shelf_label="私人唱片架",
            mode_label="",
            album_name="失忆年代：被遗忘的一把手术刀",
            track_title="茶馆",
            artist="梁翘柏",
            playing=playing,
            album_index=3,
            album_count=14,
            track_index=0,
            track_count=11,
            publish_time=1262275200000,
            battery_pct=86,
            ext_power=True,
        )
        img = render_card_image(model, orient="landscape", fmt="gray4")
        levels = set(img.getdata())
        assert levels.issubset({0, 85, 170, 255})
        assert 0 in levels and 255 in levels
        # Top-right landscape status badge (x=456..540, y=20..50) has both black and white pixels
        badge_crop = img.crop((456, 20, 540, 50))
        badge_vals = set(badge_crop.getdata())
        assert 0 in badge_vals and 255 in badge_vals


def test_render_portrait_record_sleeve_gray4_and_mono():
    model = RenderModel(
        album_name="Jay",
        track_title="可爱女人",
        artist="周杰伦",
        playing=True,
        album_index=0,
        album_count=14,
        track_index=0,
        track_count=10,
        publish_time=973526400000,
        battery_pct=86,
        ext_power=False,
    )
    img_g = render_card_image(model, orient="portrait", fmt="gray4")
    assert img_g.size == (480, 800)
    assert set(img_g.getdata()).issubset({0, 85, 170, 255})
    # Bottom TRMNL status bar (y=752..800) must be solid black with white text/battery
    bar_vals = set(img_g.crop((0, 752, 480, 800)).getdata())
    assert bar_vals == {0, 255}

    img_m = render_card_image(model, orient="portrait", fmt="mono")
    assert img_m.size == (480, 800)
    assert set(img_m.getdata()).issubset({0, 255})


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
        (DEFAULT_PROFILE, "landscape", "gray4", GRAY4_BYTES),
        (DEFAULT_PROFILE, "landscape", "mono", MONO_BYTES),
        (PICO_PROFILE, "landscape", "gray16", PICO_GRAY16_BYTES),
        (PICO_PROFILE, "landscape", "mono", PICO_MONO_BYTES),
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
    ("profile_id", "fmt", "bx", "by", "h", "pad_x", "icon_w"),
    [
        (DEFAULT_PROFILE, "gray4", 456, 20, 30, 12, 12),
        (PICO_PROFILE, "gray16", 648, 28, 44, 16, 16),
    ],
)
@pytest.mark.parametrize("lang", ["zh", "en"])
def test_landscape_status_badge_pause_while_playing_and_play_when_paused(
    profile_id: str,
    fmt: str,
    bx: int,
    by: int,
    h: int,
    pad_x: int,
    icon_w: int,
    lang: str,
):
    ix = bx + pad_x
    cy = by + h // 2
    half_icon = max(6, h // 5)
    bar_w = max(3, icon_w // 4)

    playing_model = RenderModel(
        album_name="Jay",
        track_title="可爱女人",
        artist="周杰伦",
        playing=True,
        track_index=0,
        track_count=10,
        language=lang,
    )
    img_play = render_card_image(playing_model, orient="landscape", fmt=fmt, profile=profile_id)
    # Playing state -> solid black badge with white two-bar (||) icon
    assert img_play.getpixel((ix + 1 + bar_w // 2, cy)) == 255
    assert img_play.getpixel((ix + icon_w // 2, cy)) == 0
    assert img_play.getpixel((ix + icon_w - 1 - bar_w // 2, cy)) == 255

    paused_model = RenderModel(
        album_name="Jay",
        track_title="可爱女人",
        artist="周杰伦",
        playing=False,
        track_index=0,
        track_count=10,
        language=lang,
    )
    img_pause = render_card_image(paused_model, orient="landscape", fmt=fmt, profile=profile_id)
    # Paused state -> outlined white badge with black right-pointing triangle (>)
    assert img_pause.getpixel((ix + 1, cy)) == 0
    assert img_pause.getpixel((ix + icon_w - 1, cy)) == 0
    assert img_pause.getpixel((ix + icon_w - 1, cy - half_icon)) == 255


@pytest.mark.parametrize("font_size", [16, 24])
def test_cjk_aligned_digits_vertical_center_matches_hanzi(font_size: int):
    font = _load_font(font_size, bold=False)

    def _vertical_bounds(text: str) -> tuple[int, int]:
        canvas = Image.new("L", (400, 80), 255)
        draw = ImageDraw.Draw(canvas)
        _draw_cjk_aligned_text(draw, 16, 20, text, font, fill=0)
        binary = canvas.point(lambda v: 0 if v < 165 else 255, mode="L")
        ys = [
            y
            for y in range(binary.height)
            for x in range(binary.width)
            if binary.getpixel((x, y)) == 0
        ]
        assert ys
        return min(ys), max(ys)

    zh_min, zh_max = _vertical_bounds("发行于年月收录首")
    num_min, num_max = _vertical_bounds("发行于20091020")
    # Measure digits alone via _draw_cjk_aligned_text vs pure hanzi via same baseline
    canvas_num = Image.new("L", (400, 80), 255)
    draw_num = ImageDraw.Draw(canvas_num)
    _draw_cjk_aligned_text(draw_num, 16, 20, "字20091020", font, fill=0)
    bin_num = canvas_num.point(lambda v: 0 if v < 165 else 255, mode="L")
    # Inspect x>=45 where only the digits "20091020" lie
    char_w = int(round(draw_num.textlength("字", font=font)))
    digit_ys = [
        y
        for y in range(bin_num.height)
        for x in range(16 + char_w + 1, bin_num.width)
        if bin_num.getpixel((x, y)) == 0
    ]
    assert digit_ys
    zh_mid = (zh_min + zh_max) / 2.0
    digit_mid = (min(digit_ys) + max(digit_ys)) / 2.0
    assert abs(zh_mid - digit_mid) <= 1.5
    assert num_min <= zh_max and num_max >= zh_min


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

    raw_zh = render_bsp_payload(m_zh, orient=orient, fmt=fmt, profile=profile_id)
    raw_en = render_bsp_payload(m_en, orient=orient, fmt=fmt, profile=profile_id)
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
    img_g16 = render_card_image(model, orient="landscape", fmt="gray16", profile=PICO_PROFILE)
    # Text region on white background (right column) uses intermediate AA gray levels
    text_crop = img_g16.crop((648, 120, 1184, 420))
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
    bottom_margin = img.crop((0, spec.cy + case_h + spec.ext_b + 16, spec.stage_w, spec.stage_h))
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
def test_sticky_portrait_coverflow_gray4_and_mono(fmt: str, expected_len: int, allowed: set[int]):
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
    img_full = render_card_image(m_full, orient="portrait", fmt=fmt)
    assert img_full.size == (480, 800)
    assert set(img_full.tobytes()).issubset(allowed)
    assert len(render_bsp_payload(m_full, orient="portrait", fmt=fmt)) == expected_len

    # Pure-white outer corner stays clean white
    assert img_full.getpixel((1, 1)) == 255

    # Center cover (x=112..367, y=92..347) has crisp 1px black border even for solid white cover
    m_white = RenderModel(
        album_name="White Album",
        artist="Tester",
        album_index=4,
        album_count=5,
        cover_bytes=white_cover,
        prev_covers=(black_cover, mid_cover),
        next_covers=(black_cover, mid_cover),
    )
    img_white = render_card_image(m_white, orient="portrait", fmt=fmt)
    assert img_white.getpixel((112, 180)) == 0
    assert img_white.getpixel((367, 180)) == 0
    assert img_white.getpixel((240, 92)) == 0

    # Left & right tilted wing regions (x=30..96, y=140..280) contain non-white wing pixels when neighbors present
    left_wing = img_full.crop((30, 140, 96, 280))
    right_wing = img_full.crop((384, 140, 450, 280))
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
    img_single = render_card_image(m_single, orient="portrait", fmt=fmt)
    assert set(img_single.crop((24, 100, 96, 320)).getdata()) == {255}
    assert set(img_single.crop((384, 100, 456, 320)).getdata()) == {255}

    # Reflection below center dark cover has non-white pixels (y=351..410) and fades completely to white by y=460..498
    refl_crop = img_full.crop((140, 352, 340, 405))
    assert any(px < 255 for px in refl_crop.tobytes())
    fade_end = img_full.crop((120, 460, 360, 498))
    assert set(fade_end.getdata()) == {255}

    # Scrubber thumb shifts from left end (album_index=0) to right end (album_index=4)
    assert img_full.getpixel((116, 700)) == 0
    assert img_white.getpixel((364, 700)) == 0


def test_sticky_portrait_coverflow_cache_key_includes_neighbors():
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
    p1 = render_bsp_payload(m1, orient="portrait", fmt="gray4")
    p2 = render_bsp_payload(m2, orient="portrait", fmt="gray4")
    p3 = render_bsp_payload(m3, orient="portrait", fmt="gray4")
    assert p1 != p2
    assert p1 != p3
    assert p2 != p3


@pytest.mark.parametrize("lang", ["zh", "en"])
def test_sticky_portrait_coverflow_bilingual(lang: str):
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
    img = render_card_image(model, orient="portrait", fmt="gray4")
    assert img.size == (480, 800)
    assert set(img.tobytes()).issubset({0, 85, 170, 255})
    # Header area (y=18..46) and centered metadata area (y=510..660) both render dark ink pixels
    assert any(px == 0 for px in img.crop((24, 18, 456, 46)).tobytes())
    assert any(px == 0 for px in img.crop((28, 510, 452, 660)).tobytes())
