#include "pico_canvas.h"

#include <stdio.h>
#include <string.h>

#include "bsp_epd.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "mono_expand.h"
#include "read_pico_board.h"

#define EPD_IDLE_POWEROFF_MS 8000LL

static uint8_t *s_canvas;
static uint8_t *s_last_album;
static bool s_has_last_album;
static bool s_last_album_landscape;
static bool s_last_album_flip_180;
static bool s_bridge_frame_on_screen;
static bool s_rails_on;
static bool s_flip_180;
static int64_t s_last_present_ms;

/* Compact 5x7 ASCII font (0x20..0x5F, lowercase mapped to uppercase). */
static const uint8_t s_font5x7[][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x00, 0x00, 0x5F, 0x00, 0x00}, /* '!' */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* '"' */
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, /* '#' */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12}, /* '$' */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* '%' */
    {0x36, 0x49, 0x55, 0x22, 0x50}, /* '&' */
    {0x00, 0x05, 0x03, 0x00, 0x00}, /* '\'' */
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
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* '\\' */
    {0x00, 0x41, 0x41, 0x7F, 0x00}, /* ']' */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* '^' */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* '_' */
};

esp_err_t pico_canvas_init(void)
{
    s_canvas = heap_caps_malloc(BSP_EPD_GRAY16_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    s_last_album = heap_caps_malloc(BSP_EPD_GRAY16_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    if (!s_canvas || !s_last_album) {
        return ESP_ERR_NO_MEM;
    }
    memset(s_canvas, 0xFF, BSP_EPD_GRAY16_FRAME_BYTES);
    memset(s_last_album, 0xFF, BSP_EPD_GRAY16_FRAME_BYTES);
    s_has_last_album = false;
    s_rails_on = false;
    s_flip_180 = false;
    s_last_present_ms = esp_timer_get_time() / 1000;
    return ESP_OK;
}

void pico_canvas_set_flip180(bool flip_180)
{
    s_flip_180 = flip_180;
}

static inline void set_pixel(bool landscape, int lx, int ly, uint8_t gray16)
{
    /* Match epdiy EPD_ROT_INVERTED_PORTRAIT & Mac orient_to_wire */
    int nx = landscape ? lx : ly;
    int ny = landscape ? ly : (BSP_EPD_HEIGHT - 1 - lx);
    if (landscape && s_flip_180) {
        nx = (BSP_EPD_WIDTH - 1) - nx;
        ny = (BSP_EPD_HEIGHT - 1) - ny;
    }
    if (nx < 0 || nx >= BSP_EPD_WIDTH || ny < 0 || ny >= BSP_EPD_HEIGHT) return;

    size_t idx = (size_t)ny * BSP_EPD_GRAY16_STRIDE + (size_t)(nx >> 1);
    uint8_t val = gray16 & 0x0FU;
    if ((nx & 1) == 0) {
        s_canvas[idx] = (uint8_t)((s_canvas[idx] & 0xF0U) | val);
    } else {
        s_canvas[idx] = (uint8_t)((s_canvas[idx] & 0x0FU) | (val << 4));
    }
}

static void fill_rect(bool landscape, int x, int y, int w, int h, uint8_t gray16)
{
    for (int dy = 0; dy < h; dy++) {
        for (int dx = 0; dx < w; dx++) {
            set_pixel(landscape, x + dx, y + dy, gray16);
        }
    }
}

static void draw_rect(bool landscape, int x, int y, int w, int h, int t, uint8_t gray16)
{
    fill_rect(landscape, x, y, w, t, gray16);
    fill_rect(landscape, x, y + h - t, w, t, gray16);
    fill_rect(landscape, x, y, t, h, gray16);
    fill_rect(landscape, x + w - t, y, t, h, gray16);
}

static void draw_char(bool landscape, int x, int y, char c, int scale, uint8_t gray16)
{
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c < 0x20 || c > 0x5F) c = '?';
    const uint8_t *glyph = s_font5x7[c - 0x20];
    for (int col = 0; col < 5; col++) {
        uint8_t bits = glyph[col];
        for (int row = 0; row < 7; row++) {
            if (bits & (1U << row)) {
                fill_rect(landscape, x + col * scale, y + row * scale, scale, scale, gray16);
            }
        }
    }
}

static int draw_text_wrapped(bool landscape, int x, int y, const char *str, int scale, uint8_t gray16,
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
            draw_char(landscape, x + i * step, y, p[i], scale, gray16);
        }
        p += take;
        y += line_h;
        line++;
    }
    return y;
}

void pico_canvas_render_setup(bool landscape)
{
    memset(s_canvas, 0xFF, BSP_EPD_GRAY16_FRAME_BYTES);
    int w = landscape ? BSP_EPD_WIDTH : BSP_EPD_PORTRAIT_WIDTH;
    int h = landscape ? BSP_EPD_HEIGHT : BSP_EPD_PORTRAIT_HEIGHT;
    int m = 48;
    int tw = w - m * 2;

    draw_rect(landscape, 20, 20, w - 40, h - 40, 3, 0x0);
    draw_text_wrapped(landscape, m, 64, "PAPERCRATE READ PICO / WIFI SETUP", 3, 0x0, tw, 34, 2);
    fill_rect(landscape, m, 148, tw, 3, 0x6);
    draw_text_wrapped(landscape, m, 186, "1. JOIN WIFI: PAPERCRATE-SETUP", 3, 0x0, tw, 36, 2);
    draw_text_wrapped(landscape, m, 270, "2. OPEN: HTTP://192.168.4.1", 3, 0x0, tw, 36, 2);
    draw_text_wrapped(landscape, m, 354, "3. ENTER 2.4GHZ WIFI + MAC IP", 3, 0x4, tw, 36, 2);

    fill_rect(landscape, m, h - 96, tw, 2, 0xA);
    draw_text_wrapped(landscape, m, h - 70, "KEY1/KEY3=ALBUM  KEY2=REFRESH/SETUP", 2, 0x4, tw, 24, 1);
}

void pico_canvas_render_status(bool landscape, const char *headline, const char *line1, const char *line2)
{
    memset(s_canvas, 0xFF, BSP_EPD_GRAY16_FRAME_BYTES);
    int w = landscape ? BSP_EPD_WIDTH : BSP_EPD_PORTRAIT_WIDTH;
    int h = landscape ? BSP_EPD_HEIGHT : BSP_EPD_PORTRAIT_HEIGHT;
    int m = 40;
    int tw = w - m * 2;

    draw_text_wrapped(landscape, m, 36, "PAPERCRATE READ PICO / SYSTEM", 2, 0x4, tw, 24, 1);
    fill_rect(landscape, m, 68, tw, 2, 0x0);

    int y = draw_text_wrapped(landscape, m, 108, headline, 4, 0x0, tw, 44, 2);
    fill_rect(landscape, m, y + 16, tw, 2, 0x8);

    y = draw_text_wrapped(landscape, m, y + 48, line1, 3, 0x2, tw, 34, 2);
    draw_text_wrapped(landscape, m, y + 20, line2, 3, 0x4, tw, 34, 2);

    fill_rect(landscape, m, h - 76, tw, 2, 0x0);
    draw_text_wrapped(landscape, m, h - 52, "HOLD KEY2 1.5S FOR WIFI SETUP", 2, 0x4, tw, 24, 1);
}

void pico_canvas_render_sleep(bool landscape)
{
    memset(s_canvas, 0xFF, BSP_EPD_GRAY16_FRAME_BYTES);
    int w = landscape ? BSP_EPD_WIDTH : BSP_EPD_PORTRAIT_WIDTH;
    int h = landscape ? BSP_EPD_HEIGHT : BSP_EPD_PORTRAIT_HEIGHT;
    int m = 48;
    int tw = w - m * 2;

    draw_text_wrapped(landscape, m, 36, "PAPERCRATE READ PICO / SLEEP", 2, 0x4, tw, 24, 1);
    fill_rect(landscape, m, 68, tw, 2, 0x0);

    int y = draw_text_wrapped(landscape, m, h / 2 - 70, "PAPERCRATE SLEEPING", 4, 0x0, tw, 44, 2);
    y = draw_text_wrapped(landscape, m, y + 24, "MAC PLAYBACK CONTINUES", 3, 0x4, tw, 34, 2);
    draw_text_wrapped(landscape, m, y + 18, "PRESS POWER KEY TO WAKE", 2, 0x2, tw, 26, 2);
}

void pico_canvas_render_offline_overlay(bool landscape, const char *ip_str, const char *host, uint16_t port)
{
    char l1[96];
    char l2[96];
    snprintf(l1, sizeof(l1), "PICO IP: %s", ip_str ? ip_str : "0.0.0.0");
    snprintf(l2, sizeof(l2), "BRIDGE OFFLINE: %s:%u", host ? host : "0.0.0.0", port);

    if (!s_has_last_album) {
        pico_canvas_render_status(landscape, "WAITING FOR MAC BRIDGE", l1, l2);
        return;
    }

    memcpy(s_canvas, s_last_album, BSP_EPD_GRAY16_FRAME_BYTES);
    landscape = s_last_album_landscape;
    bool live_flip_180 = s_flip_180;
    s_flip_180 = s_last_album_flip_180;
    int w = landscape ? BSP_EPD_WIDTH : BSP_EPD_PORTRAIT_WIDTH;
    int h = landscape ? BSP_EPD_HEIGHT : BSP_EPD_PORTRAIT_HEIGHT;
    int bar_h = 84;
    int bar_y = h - bar_h - 20;
    int bar_x = 24;
    int bar_w = w - 48;

    fill_rect(landscape, bar_x, bar_y, bar_w, bar_h, 0xF);
    draw_rect(landscape, bar_x, bar_y, bar_w, bar_h, 3, 0x0);
    draw_text_wrapped(landscape, bar_x + 20, bar_y + 18, l2, 2, 0x0, bar_w - 40, 24, 1);
    draw_text_wrapped(landscape, bar_x + 20, bar_y + 48, "RETRYING · PRESS KEY2 HOLD FOR SETUP", 2, 0x5, bar_w - 40, 22, 1);
    s_flip_180 = live_flip_180;
}

static void mark_presented(esp_err_t err)
{
    (void)err;
    s_rails_on = read_pico_rails_on();
    if (s_rails_on) {
        s_last_present_ms = esp_timer_get_time() / 1000;
    }
}

bool pico_canvas_bridge_frame_on_screen(void)
{
    return s_bridge_frame_on_screen;
}

esp_err_t pico_canvas_present_gray16(bool full_gc16)
{
    s_bridge_frame_on_screen = false;
    esp_err_t err = bsp_epd_update_gray16(s_canvas, full_gc16);
    mark_presented(err);
    return err;
}

esp_err_t pico_canvas_blit_raw_gray16(const uint8_t *gray16_415872, bool landscape, bool full_gc16)
{
    if (!gray16_415872) return ESP_ERR_INVALID_ARG;
    s_bridge_frame_on_screen = false;
    memcpy(s_canvas, gray16_415872, BSP_EPD_GRAY16_FRAME_BYTES);
    if (s_flip_180) {
        pico_gray16_rotate_180(s_canvas, BSP_EPD_GRAY16_FRAME_BYTES);
    }
    esp_err_t err = bsp_epd_update_gray16(s_canvas, full_gc16);
    if (err == ESP_OK) {
        memcpy(s_last_album, s_canvas, BSP_EPD_GRAY16_FRAME_BYTES);
        s_last_album_landscape = landscape;
        s_last_album_flip_180 = s_flip_180;
        s_has_last_album = true;
        s_bridge_frame_on_screen = true;
    }
    mark_presented(err);
    return err;
}

esp_err_t pico_canvas_blit_raw_mono(const uint8_t *mono_103968, bool full_refresh)
{
    if (!mono_103968) return ESP_ERR_INVALID_ARG;
    s_bridge_frame_on_screen = false;
    esp_err_t err = bsp_epd_update_mono(mono_103968, full_refresh);
    mark_presented(err);
    return err;
}

void pico_canvas_tick_idle(int64_t now_ms)
{
    if (s_rails_on && (now_ms - s_last_present_ms) >= EPD_IDLE_POWEROFF_MS) {
        bsp_epd_poweroff_rails();
        s_rails_on = false;
    }
}
