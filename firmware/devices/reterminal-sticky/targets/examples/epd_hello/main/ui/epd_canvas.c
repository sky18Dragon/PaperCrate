#include "epd_canvas.h"

#include <stdio.h>
#include <string.h>

#include "bsp_epd.h"
#include "core/epd_refresh_policy.h"
#include "esp_heap_caps.h"

static uint8_t *s_gray4;
static uint8_t *s_mono_curr;
static uint8_t *s_mono_prev;
static bool s_has_prev;
static bool s_panel_is_gray4;

/* Compact 5x7 ASCII font (0x20..0x5F, lowercase mapped to uppercase). */
static const uint8_t s_font5x7[][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x00, 0x00, 0x5F, 0x00, 0x00}, /* '!' */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* '"' */
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, /* '#' */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12}, /* '$' */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* '%' */
    {0x36, 0x49, 0x55, 0x22, 0x50}, /* '&' */
    {0x00, 0x05, 0x03, 0x00, 0x00}, /* ''' */
    {0x00, 0x1C, 0x22, 0x41, 0x00}, /* '(' */
    {0x00, 0x41, 0x22, 0x1C, 0x00}, /* ')' */
    {0x14, 0x08, 0x3E, 0x08, 0x14}, /* '*' */
    {0x08, 0x08, 0x3E, 0x08, 0x08}, /* '+' */
    {0x00, 0x50, 0x30, 0x00, 0x00}, /* ',' */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* '-' */
    {0x00, 0x60, 0x60, 0x00, 0x00}, /* '.' */
    {0x20, 0x10, 0x08, 0x04, 0x02}, /* '/' */
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, /* '0' */
    {0x00, 0x42, 0x7F, 0x40, 0x00}, /* '1' */
    {0x42, 0x61, 0x51, 0x49, 0x46}, /* '2' */
    {0x21, 0x41, 0x45, 0x4B, 0x31}, /* '3' */
    {0x18, 0x14, 0x12, 0x7F, 0x10}, /* '4' */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* '5' */
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, /* '6' */
    {0x01, 0x71, 0x09, 0x05, 0x03}, /* '7' */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* '8' */
    {0x06, 0x49, 0x49, 0x29, 0x1E}, /* '9' */
    {0x00, 0x36, 0x36, 0x00, 0x00}, /* ':' */
    {0x00, 0x56, 0x36, 0x00, 0x00}, /* ';' */
    {0x08, 0x14, 0x22, 0x41, 0x00}, /* '<' */
    {0x14, 0x14, 0x14, 0x14, 0x14}, /* '=' */
    {0x00, 0x41, 0x22, 0x14, 0x08}, /* '>' */
    {0x02, 0x01, 0x51, 0x09, 0x06}, /* '?' */
    {0x32, 0x49, 0x79, 0x41, 0x3E}, /* '@' */
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, /* 'A' */
    {0x7F, 0x49, 0x49, 0x49, 0x36}, /* 'B' */
    {0x3E, 0x41, 0x41, 0x41, 0x22}, /* 'C' */
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, /* 'D' */
    {0x7F, 0x49, 0x49, 0x49, 0x41}, /* 'E' */
    {0x7F, 0x09, 0x09, 0x09, 0x01}, /* 'F' */
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, /* 'G' */
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, /* 'H' */
    {0x00, 0x41, 0x7F, 0x41, 0x00}, /* 'I' */
    {0x20, 0x40, 0x41, 0x3F, 0x01}, /* 'J' */
    {0x7F, 0x08, 0x14, 0x22, 0x41}, /* 'K' */
    {0x7F, 0x40, 0x40, 0x40, 0x40}, /* 'L' */
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, /* 'M' */
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, /* 'N' */
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, /* 'O' */
    {0x7F, 0x09, 0x09, 0x09, 0x06}, /* 'P' */
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, /* 'Q' */
    {0x7F, 0x09, 0x19, 0x29, 0x46}, /* 'R' */
    {0x46, 0x49, 0x49, 0x49, 0x31}, /* 'S' */
    {0x01, 0x01, 0x7F, 0x01, 0x01}, /* 'T' */
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, /* 'U' */
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, /* 'V' */
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, /* 'W' */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* 'X' */
    {0x07, 0x08, 0x70, 0x08, 0x07}, /* 'Y' */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* 'Z' */
    {0x00, 0x7F, 0x41, 0x41, 0x00}, /* '[' */
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* '\' */
    {0x00, 0x41, 0x41, 0x7F, 0x00}, /* ']' */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* '^' */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* '_' */
};

esp_err_t epd_canvas_init(void)
{
    esp_err_t err = bsp_epd_init();
    if (err != ESP_OK) return err;

    s_gray4 = heap_caps_malloc(BSP_EPD_GRAY4_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    s_mono_curr = heap_caps_malloc(BSP_EPD_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    s_mono_prev = heap_caps_malloc(BSP_EPD_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    if (!s_gray4 || !s_mono_curr || !s_mono_prev) {
        return ESP_ERR_NO_MEM;
    }

    memset(s_gray4, 0xFF, BSP_EPD_GRAY4_FRAME_BYTES);
    memset(s_mono_curr, 0xFF, BSP_EPD_FRAME_BYTES);
    memset(s_mono_prev, 0xFF, BSP_EPD_FRAME_BYTES);
    s_has_prev = false;
    s_panel_is_gray4 = false;
    return ESP_OK;
}

static inline void set_pixel(bool landscape, int x, int y, uint8_t gray4)
{
    int bsp_x = landscape ? (BSP_EPD_WIDTH - 1 - y) : x;
    int bsp_y = landscape ? x : y;
    if (bsp_x < 0 || bsp_x >= BSP_EPD_WIDTH || bsp_y < 0 || bsp_y >= BSP_EPD_HEIGHT) return;

    /* 2 bpp MSB first into s_gray4 */
    int shift = 6 - 2 * (bsp_x & 3);
    size_t g_idx = (size_t)bsp_y * BSP_EPD_GRAY4_ROW_BYTES + (bsp_x / 4);
    s_gray4[g_idx] = (uint8_t)((s_gray4[g_idx] & ~(0x03 << shift)) | ((gray4 & 0x03) << shift));

    /* 1 bpp MSB first into s_mono_curr (ordered 2x2 threshold for gray levels) */
    bool white;
    if (gray4 >= 3) white = true;
    else if (gray4 == 0) white = false;
    else if (gray4 == 2) white = (((x + y) & 1) == 0) || ((x & 1) == 0);
    else white = (((x & 1) == 0) && ((y & 1) == 0));

    size_t m_idx = (size_t)bsp_y * BSP_EPD_ROW_BYTES + (bsp_x / 8);
    uint8_t mask = (uint8_t)(0x80 >> (bsp_x & 7));
    if (white) s_mono_curr[m_idx] |= mask;
    else s_mono_curr[m_idx] &= (uint8_t)~mask;
}

static void fill_rect(bool landscape, int x, int y, int w, int h, uint8_t gray4)
{
    for (int dy = 0; dy < h; dy++) {
        for (int dx = 0; dx < w; dx++) {
            set_pixel(landscape, x + dx, y + dy, gray4);
        }
    }
}

static void draw_rect(bool landscape, int x, int y, int w, int h, int t, uint8_t gray4)
{
    fill_rect(landscape, x, y, w, t, gray4);
    fill_rect(landscape, x, y + h - t, w, t, gray4);
    fill_rect(landscape, x, y, t, h, gray4);
    fill_rect(landscape, x + w - t, y, t, h, gray4);
}

static void draw_char(bool landscape, int x, int y, char c, int scale, uint8_t gray4)
{
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c < 0x20 || c > 0x5F) c = '?';
    const uint8_t *glyph = s_font5x7[c - 0x20];
    for (int col = 0; col < 5; col++) {
        uint8_t bits = glyph[col];
        for (int row = 0; row < 7; row++) {
            if (bits & (1 << row)) {
                fill_rect(landscape, x + col * scale, y + row * scale, scale, scale, gray4);
            }
        }
    }
}

static void draw_text(bool landscape, int x, int y, const char *str, int scale, uint8_t gray4, int max_w)
{
    if (!str) return;
    int step = 6 * scale;
    int cx = x;
    while (*str && (cx + 5 * scale - x) <= max_w) {
        draw_char(landscape, cx, y, *str++, scale, gray4);
        cx += step;
    }
}

static int draw_text_wrapped(bool landscape, int x, int y, const char *str, int scale, uint8_t gray4,
                             int max_w, int line_h, int max_lines)
{
    if (!str || max_lines <= 0) return y;
    int step = 6 * scale;
    int max_chars = max_w / step;
    if (max_chars < 1) max_chars = 1;

    const char *p = str;
    int line = 0;
    while (*p && line < max_lines) {
        while (*p == ' ') p++;
        if (!*p) break;

        int len = (int)strlen(p);
        int take = (len <= max_chars) ? len : max_chars;
        if (len > max_chars && line + 1 < max_lines) {
            int sp = take;
            while (sp > 0 && p[sp] != ' ') sp--;
            if (sp > 2) take = sp;
        }

        for (int i = 0; i < take; i++) {
            draw_char(landscape, x + i * step, y, p[i], scale, gray4);
        }
        p += take;
        y += line_h;
        line++;
    }
    return y;
}

static void draw_cover_art(bool landscape, int x0, int y0, int size, uint8_t variant)
{
    fill_rect(landscape, x0, y0, size, size, 3);
    int cx = size / 2;
    int cy = size / 2;
    int r_outer = (size * 42) / 100;
    int r_inner = (size * 15) / 100;
    int r_hole = (size * 4) / 100;

    for (int dy = 0; dy < size; dy++) {
        for (int dx = 0; dx < size; dx++) {
            int rx = dx - cx;
            int ry = dy - cy;
            int d2 = rx * rx + ry * ry;
            uint8_t g = 3;

            if ((variant & 3) == 0) {
                /* Classic vinyl sleeve */
                if (d2 <= r_hole * r_hole) g = 3;
                else if (d2 <= r_inner * r_inner) g = 2;
                else if (d2 <= r_outer * r_outer) g = ((d2 / 900) % 3 == 0) ? 1 : 0;
                else g = ((dx + dy) < size) ? 2 : 3;
            } else if ((variant & 3) == 1) {
                /* Geometric Bauhaus blocks */
                if (dx < size / 2 && dy < size / 2) g = 0;
                else if (d2 <= r_outer * r_outer) g = 1;
                else if (dy > (size * 2) / 3) g = 2;
                else g = 3;
            } else if ((variant & 3) == 2) {
                /* Diagonal sleeve waves */
                int band = ((dx + dy) / 36) % 4;
                g = (uint8_t)band;
            } else {
                /* Minimalist concentric rings */
                int ring = (d2 / 1400) % 4;
                g = (d2 <= r_outer * r_outer) ? (uint8_t)ring : 2;
            }
            set_pixel(landscape, x0 + dx, y0 + dy, g);
        }
    }
    draw_rect(landscape, x0, y0, size, size, 3, 0);
}

void epd_canvas_render_card(const epd_card_model_t *m)
{
    memset(s_gray4, 0xFF, BSP_EPD_GRAY4_FRAME_BYTES);
    memset(s_mono_curr, 0xFF, BSP_EPD_FRAME_BYTES);

    int w = m->landscape ? 800 : 480;
    int h = m->landscape ? 480 : 800;

    /* Subtle outer frame */
    draw_rect(m->landscape, 8, 8, w - 16, h - 16, 2, 2);

    char header[48];
    snprintf(header, sizeof(header), "%s", m->shelf_label ? m->shelf_label : "CRATE");

    char pwr[24];
    if (m->battery_valid) {
        snprintf(pwr, sizeof(pwr), "%s %u%%", m->ext_power ? "USB" : "BAT", m->battery_pct);
    } else {
        snprintf(pwr, sizeof(pwr), "%s --%%", m->ext_power ? "USB" : "BAT");
    }

    if (m->landscape) {
        int cover_sz = 360;
        draw_cover_art(true, 44, 60, cover_sz, m->art_variant);

        int tx = 440;
        int tw = 320;
        draw_text(true, tx, 58, "PAPERCRATE", 2, 1, tw);
        draw_text(true, tx, 84, header, 2, 0, tw);
        fill_rect(true, tx, 108, tw, 2, 1);

        draw_text(true, tx, 136, m->track_title, 3, 0, tw);
        draw_text(true, tx, 184, m->artist, 2, 1, tw);
        draw_text(true, tx, 220, m->album_name, 2, 2, tw);

        const char *badge = m->pending_confirm ? "SWITCHING (2S)..." : (m->playing ? "> PLAYING" : "|| PAUSED");
        fill_rect(true, tx, 286, 240, 36, m->pending_confirm ? 2 : 0);
        draw_text(true, tx + 12, 297, badge, 2, m->pending_confirm ? 0 : 3, 220);

        /* Album shelf index dots */
        for (int i = 0; i < m->album_count && i < 10; i++) {
            int dx = tx + i * 24;
            if (i == m->album_index) fill_rect(true, dx, 360, 14, 14, 0);
            else draw_rect(true, dx, 360, 14, 14, 2, 1);
        }

        draw_text(true, tx, 408, pwr, 2, 1, 180);
        draw_text(true, tx + 190, 408, "WIFI:M1", 2, 2, 130);
    } else {
        int cover_sz = 360;
        draw_cover_art(false, 60, 64, cover_sz, m->art_variant);

        int tx = 60;
        int tw = 360;
        draw_text(false, tx, 30, header, 2, 1, 220);
        draw_text(false, 310, 30, pwr, 2, 1, 150);

        draw_text(false, tx, 462, m->track_title, 3, 0, tw);
        draw_text(false, tx, 512, m->artist, 2, 1, tw);
        draw_text(false, tx, 548, m->album_name, 2, 2, tw);

        fill_rect(false, tx, 616, 220, 40, 0);
        draw_text(false, tx + 16, 628, m->playing ? "> PLAYING" : "|| PAUSED", 2, 3, 190);

        for (int i = 0; i < m->album_count && i < 10; i++) {
            int dx = tx + i * 26;
            if (i == m->album_index) fill_rect(false, dx, 692, 14, 14, 0);
            else draw_rect(false, dx, 692, 14, 14, 2, 1);
        }
        draw_text(false, tx, 740, "ROTATE HORIZONTAL TO PLAY", 2, 2, tw);
    }
}

void epd_canvas_render_setup(bool landscape)
{
    memset(s_gray4, 0xFF, BSP_EPD_GRAY4_FRAME_BYTES);
    memset(s_mono_curr, 0xFF, BSP_EPD_FRAME_BYTES);
    int w = landscape ? 800 : 480;
    int h = landscape ? 480 : 800;
    draw_rect(landscape, 16, 16, w - 32, h - 32, 3, 0);
    draw_text(landscape, 48, 56, "PAPERCRATE WIFI SETUP", 3, 0, w - 96);
    fill_rect(landscape, 48, 96, w - 96, 3, 1);
    draw_text(landscape, 48, 136, "1. JOIN WIFI: PAPERCRATE-SETUP", 2, 0, w - 96);
    draw_text(landscape, 48, 184, "2. OPEN: HTTP://192.168.4.1", 2, 0, w - 96);
    draw_text(landscape, 48, 232, "3. ENTER 2.4GHZ WIFI + MAC IP", 2, 1, w - 96);
    draw_text(landscape, 48, h - 72, "HOLD UP+DOWN 2S TO REOPEN SETUP", 2, 2, w - 96);
}

void epd_canvas_render_status(bool landscape, const char *headline, const char *line1, const char *line2)
{
    memset(s_gray4, 0xFF, BSP_EPD_GRAY4_FRAME_BYTES);
    memset(s_mono_curr, 0xFF, BSP_EPD_FRAME_BYTES);
    int w = landscape ? 800 : 480;
    int h = landscape ? 480 : 800;
    int margin = 28;
    int tw = w - margin * 2;
    /* Render all fast-mono system text in pure black (gray4=0) to avoid 2x2 dithering breakup. */
    draw_text(landscape, margin, 22, "PAPERCRATE / SYSTEM", 2, 0, tw);
    fill_rect(landscape, margin, 48, tw, 2, 0);

    int y = draw_text_wrapped(landscape, margin, 82, headline, 3, 0, tw, 32, 2);
    fill_rect(landscape, margin, y + 10, tw, 1, 0);

    y = draw_text_wrapped(landscape, margin, y + 36, line1, 2, 0, tw, 24, 2);
    draw_text_wrapped(landscape, margin, y + 16, line2, 2, 0, tw, 24, 2);

    fill_rect(landscape, margin, h - 56, tw, 2, 0);
    draw_text_wrapped(landscape, margin, h - 38, "HOLD UP+DOWN 2S FOR WIFI SETUP", 2, 0, tw, 20, 1);
}

static void render_sleep(bool landscape)
{
    memset(s_gray4, 0xFF, BSP_EPD_GRAY4_FRAME_BYTES);
    memset(s_mono_curr, 0xFF, BSP_EPD_FRAME_BYTES);
    int w = landscape ? 800 : 480;
    int h = landscape ? 480 : 800;
    int margin = 28;
    int tw = w - margin * 2;
    draw_text(landscape, margin, 22, "PAPERCRATE / SLEEP", 2, 0, tw);
    fill_rect(landscape, margin, 48, tw, 2, 0);
    int y = draw_text_wrapped(landscape, margin, h / 2 - 44, "PAPERCRATE SLEEPING", 3, 0, tw, 32, 2);
    draw_text_wrapped(landscape, margin, y + 18, "PRESS AI KEY TO WAKE", 2, 0, tw, 24, 2);
}

static void draw_offline_icon(bool landscape, int x, int y, uint8_t gray4)
{
    /* Crisp 10x10 'X' disconnect mark (2px diagonal stroke). */
    for (int i = 0; i < 9; i++) {
        fill_rect(landscape, x + i, y + i, 2, 2, gray4);
        fill_rect(landscape, x + (8 - i), y + i, 2, 2, gray4);
    }
}

void epd_canvas_overlay_offline(bool landscape)
{
    if (!s_gray4 || !s_mono_curr) return;

    /* Badge geometry: 12px pad + 10px icon + 8px gap + 82px "OFFLINE" (scale=2) + 12px pad = 124x30 */
    const int bw = 124;
    const int bh = 30;

    if (landscape) {
        /* Landscape (800x480): replace top-left PLAYING/PAUSED badge (x=456..558, y=20..50)
         * while keeping right-aligned track counter (x>=695) and cover/divider intact. */
        fill_rect(true, 456, 18, 184, 34, 3);
        const int bx = 456;
        const int by = 20;
        draw_rect(true, bx, by, bw, bh, 2, 0);
        draw_offline_icon(true, bx + 12, by + 10, 0);
        draw_text(true, bx + 30, by + 8, "OFFLINE", 2, 0, 90);
    } else {
        /* Portrait (480x800): replace left prompt ("横置放入播放", x=24..120) inside
         * the bottom black status bar (y=752..800), leaving right battery indicator (x>=380) intact. */
        fill_rect(false, 16, 756, 336, 40, 0);
        const int bx = 24;
        const int by = 761;
        draw_rect(false, bx, by, bw, bh, 2, 3);
        draw_offline_icon(false, bx + 12, by + 10, 3);
        draw_text(false, bx + 30, by + 8, "OFFLINE", 2, 3, 90);
    }
}

bool epd_canvas_is_panel_gray4(void)
{
    return s_panel_is_gray4;
}

bool epd_canvas_mono_equals_displayed(const uint8_t *mono_48k)
{
    if (!mono_48k || !s_has_prev || s_panel_is_gray4 || !s_mono_prev) {
        return false;
    }
    return memcmp(s_mono_prev, mono_48k, BSP_EPD_FRAME_BYTES) == 0;
}

static esp_err_t epd_canvas_present_mono_curr(bool full)
{
    if (!full && s_has_prev && !s_panel_is_gray4 &&
        memcmp(s_mono_prev, s_mono_curr, BSP_EPD_FRAME_BYTES) == 0) {
        return ESP_OK;
    }

    esp_err_t err;
    if (!full && s_panel_is_gray4) {
        epd_seed_prev_from_gray4(s_gray4, s_mono_curr, s_mono_prev, BSP_EPD_FRAME_BYTES);
        err = bsp_epd_update_fast_seeded(s_mono_curr, s_mono_prev);
    } else {
        err = bsp_epd_update(s_mono_curr, (full || !s_has_prev) ? NULL : s_mono_prev, full || !s_has_prev);
    }
    if (err == ESP_OK) {
        memcpy(s_mono_prev, s_mono_curr, BSP_EPD_FRAME_BYTES);
        s_has_prev = true;
        s_panel_is_gray4 = false;
    } else {
        s_has_prev = false;
        s_panel_is_gray4 = false;
    }
    return err;
}

esp_err_t epd_canvas_present_fast(void)
{
    return epd_canvas_present_mono_curr(false);
}

esp_err_t epd_canvas_present_gray4(void)
{
    esp_err_t err = bsp_epd_update_gray4(s_gray4);
    if (err == ESP_OK) {
        s_panel_is_gray4 = true;
        s_has_prev = true;
    } else {
        s_panel_is_gray4 = false;
        s_has_prev = false;
    }
    return err;
}

esp_err_t epd_canvas_show_sleep(bool landscape)
{
    render_sleep(landscape);
    /* The fast path seeds "previous" from s_gray4, which now holds the sleep screen rather than
     * the panel content, so a gray4 panel needs a gray4 update. */
    return s_panel_is_gray4 ? epd_canvas_present_gray4() : epd_canvas_present_fast();
}

esp_err_t epd_canvas_blit_raw_mono(const uint8_t *mono_48k, bool full)
{
    if (!mono_48k) return ESP_ERR_INVALID_ARG;
    memcpy(s_mono_curr, mono_48k, BSP_EPD_FRAME_BYTES);
    return epd_canvas_present_mono_curr(full);
}

esp_err_t epd_canvas_blit_raw_gray4(const uint8_t *gray4_96k)
{
    if (!gray4_96k) return ESP_ERR_INVALID_ARG;
    memcpy(s_gray4, gray4_96k, BSP_EPD_GRAY4_FRAME_BYTES);
    esp_err_t err = bsp_epd_update_gray4(s_gray4);
    if (err == ESP_OK) {
        s_panel_is_gray4 = true;
        s_has_prev = true;
    } else {
        s_panel_is_gray4 = false;
        s_has_prev = false;
    }
    return err;
}

esp_err_t epd_canvas_sleep(void)
{
    return bsp_epd_sleep();
}
