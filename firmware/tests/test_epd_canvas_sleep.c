/* Drives the real epd_canvas.c against a simulated panel: a fast diff only moves pixels whose
 * "previous" bit differs from the target, exactly like the SSD1677 partial waveform. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bsp_epd.h"
#include "epd_canvas.h"

#define CHECK(cond) do { if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, #cond); return 1; } } while (0)

static uint8_t s_panel[BSP_EPD_GRAY4_FRAME_BYTES]; /* 2 bpp, what the user sees */

static void drive_mono(const uint8_t *frame, const uint8_t *prev)
{
    for (size_t px = 0; px < (size_t)BSP_EPD_WIDTH * BSP_EPD_HEIGHT; px++) {
        uint8_t mask = (uint8_t)(0x80U >> (px & 7U));
        bool white = (frame[px / 8U] & mask) != 0;
        if (prev && ((prev[px / 8U] & mask) != 0) == white) continue;
        unsigned shift = 6U - 2U * (unsigned)(px & 3U);
        s_panel[px / 4U] = (uint8_t)((s_panel[px / 4U] & ~(3U << shift)) | ((white ? 3U : 0U) << shift));
    }
}

esp_err_t bsp_epd_init(void) { return ESP_OK; }
esp_err_t bsp_epd_sleep(void) { return ESP_OK; }

esp_err_t bsp_epd_update(const uint8_t *frame, const uint8_t *prev, bool full)
{
    drive_mono(frame, full ? NULL : prev);
    return ESP_OK;
}

esp_err_t bsp_epd_update_fast_seeded(const uint8_t *frame, const uint8_t *prev)
{
    drive_mono(frame, prev);
    return ESP_OK;
}

esp_err_t bsp_epd_update_gray4(const uint8_t *frame)
{
    memcpy(s_panel, frame, sizeof(s_panel));
    return ESP_OK;
}

int main(void)
{
    static uint8_t cover_gray4[BSP_EPD_GRAY4_FRAME_BYTES];
    static uint8_t cover_mono[BSP_EPD_FRAME_BYTES];
    static uint8_t expected[BSP_EPD_GRAY4_FRAME_BYTES];
    for (size_t i = 0; i < sizeof(cover_gray4); i++) cover_gray4[i] = (uint8_t)(i * 37U);
    for (size_t i = 0; i < sizeof(cover_mono); i++) cover_mono[i] = (uint8_t)(i * 91U);

    CHECK(epd_canvas_init() == ESP_OK);
    for (int landscape = 0; landscape <= 1; landscape++) {
        /* Reference: sleep screen over a mono panel. */
        CHECK(epd_canvas_blit_raw_mono(cover_mono, true) == ESP_OK);
        CHECK(epd_canvas_show_sleep(landscape != 0) == ESP_OK);
        memcpy(expected, s_panel, sizeof(expected));
        CHECK(memchr(expected, 0x00, sizeof(expected)) != NULL);
        CHECK(memchr(expected, 0xFF, sizeof(expected)) != NULL);

        /* The idle polish leaves the panel in gray4: the same screen must fully appear. */
        CHECK(epd_canvas_blit_raw_gray4(cover_gray4) == ESP_OK);
        CHECK(epd_canvas_show_sleep(landscape != 0) == ESP_OK);
        CHECK(memcmp(expected, s_panel, sizeof(expected)) == 0);
    }
    printf("PASS: test_epd_canvas_sleep\n");
    return 0;
}
