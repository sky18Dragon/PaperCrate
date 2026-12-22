/*
 * Dual-orientation (Landscape 800x480 / Portrait 480x800) PSRAM EPD canvas
 * with 1-bit fast refresh and 4-level grayscale full refresh.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *shelf_label;   /* e.g. "PRIVATE CRATE" or "RECENT" */
    const char *album_name;
    const char *track_title;
    const char *artist;
    int album_index;
    int album_count;
    bool landscape;
    bool playing;
    bool pending_confirm;
    uint8_t battery_pct;
    bool battery_valid;
    bool ext_power;
    uint8_t art_variant;
} epd_card_model_t;

esp_err_t epd_canvas_init(void);
void epd_canvas_render_card(const epd_card_model_t *model);
void epd_canvas_render_setup(bool landscape);
void epd_canvas_render_status(bool landscape, const char *headline, const char *line1, const char *line2);
/* Renders and presents the sleep screen, whatever mode (mono/gray4) the panel is in. */
esp_err_t epd_canvas_show_sleep(bool landscape);

/* Overlay an OFFLINE status badge onto the retained album gray4 framebuffer
 * without wiping the current cover art or track/album details. */
void epd_canvas_overlay_offline(bool landscape);

esp_err_t epd_canvas_present_fast(void);
esp_err_t epd_canvas_present_gray4(void);

bool epd_canvas_is_panel_gray4(void);
bool epd_canvas_mono_equals_displayed(const uint8_t *mono_48k);

/* Direct raw buffer blit hooks for M3 Wi-Fi pre-rendered frames (480x800 packed). */
esp_err_t epd_canvas_blit_raw_mono(const uint8_t *mono_48k, bool full);
esp_err_t epd_canvas_blit_raw_gray4(const uint8_t *gray4_96k);
esp_err_t epd_canvas_sleep(void);

#ifdef __cplusplus
}
#endif
