from PIL import Image

from papercrate.epd_renderer import (
    BSP_H,
    BSP_W,
    GRAY4_BYTES,
    MONO_BYTES,
    RenderModel,
    orient_to_bsp,
    pack_gray4_96k,
    pack_mono_48k,
    render_bsp_payload,
    render_card_image,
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
