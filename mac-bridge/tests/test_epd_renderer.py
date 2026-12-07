import io

import pytest
from PIL import Image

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
    ("profile_id", "fmt", "expected_len"),
    [
        (DEFAULT_PROFILE, "gray4", GRAY4_BYTES),
        (DEFAULT_PROFILE, "mono", MONO_BYTES),
        (PICO_PROFILE, "gray16", PICO_GRAY16_BYTES),
        (PICO_PROFILE, "mono", PICO_MONO_BYTES),
    ],
)
@pytest.mark.parametrize("orient", ["landscape", "portrait"])
def test_jewelcase_cover_both_devices_and_black_white_borders(
    profile_id: str,
    fmt: str,
    expected_len: int,
    orient: str,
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
