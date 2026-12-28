#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t pico_canvas_init(void);

/* Enable or disable 180-degree panel flip (used for 90 deg CW landscape with USB-C on top). */
void pico_canvas_set_flip180(bool flip_180);

void pico_canvas_render_setup(bool landscape);
void pico_canvas_render_status(bool landscape, const char *headline, const char *line1, const char *line2);
void pico_canvas_render_sleep(bool landscape);
void pico_canvas_render_offline_overlay(bool landscape, const char *ip_str, const char *host, uint16_t port);

esp_err_t pico_canvas_present_gray16(bool full_gc16);
esp_err_t pico_canvas_blit_raw_gray16(const uint8_t *gray16_415872, bool landscape, bool full_gc16);
esp_err_t pico_canvas_blit_raw_mono(const uint8_t *mono_103968, bool full_refresh);

/* True while the panel shows the last blitted gray16 bridge frame, untouched by any other screen. */
bool pico_canvas_bridge_frame_on_screen(void);

/* Power off HV EPD rails if idle beyond 8 seconds since last refresh. */
void pico_canvas_tick_idle(int64_t now_ms);

#ifdef __cplusplus
}
#endif
