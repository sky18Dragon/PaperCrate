/*
 * HTTP client for PaperCrate Mac Bridge + 16-slot PSRAM mono frame cache.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "sticky_wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool online;
    char mode[24];
    bool playing;
    char shelf[16];
    int album_index;
    int album_count;
    int track_index;
    int track_count;
    int frame_ver;
    int shelf_ver;
} bridge_state_t;

esp_err_t bridge_cache_init(void);
void bridge_cache_clear(void);
void bridge_client_deinit(void);

esp_err_t bridge_client_poll_health(const sticky_wifi_cfg_t *cfg, bridge_state_t *out);

esp_err_t bridge_client_send_cmd(const sticky_wifi_cfg_t *cfg,
                                 const char *action,
                                 const char *shelf,
                                 int album_index,
                                 const char *posture,
                                 uint8_t battery_pct,
                                 bool ext_pwr,
                                 bridge_state_t *out);

/* select_album with an explicit autoplay flag (cue on the shelf, play in the now-playing posture). */
esp_err_t bridge_client_select_album(const sticky_wifi_cfg_t *cfg,
                                     const char *shelf,
                                     int album_index,
                                     const char *posture,
                                     bool autoplay,
                                     uint8_t battery_pct,
                                     bool ext_pwr,
                                     bridge_state_t *out);

/* Jump to track `track_index` (0-based) of the playing album (portrait "Up Next" tap). */
esp_err_t bridge_client_play_track(const sticky_wifi_cfg_t *cfg,
                                   int album_index,
                                   int track_index,
                                   const char *posture,
                                   uint8_t battery_pct,
                                   bool ext_pwr,
                                   bridge_state_t *out);

esp_err_t bridge_client_fetch_current_mono(const sticky_wifi_cfg_t *cfg,
                                           bool landscape,
                                           uint8_t *dst_48k);

esp_err_t bridge_client_fetch_current_gray4(const sticky_wifi_cfg_t *cfg,
                                            bool landscape,
                                            uint8_t *dst_96k);

esp_err_t bridge_client_fetch_shelf_mono(const sticky_wifi_cfg_t *cfg,
                                         const char *shelf,
                                         int album_index,
                                         bool landscape,
                                         uint8_t *dst_48k);

#ifdef __cplusplus
}
#endif
