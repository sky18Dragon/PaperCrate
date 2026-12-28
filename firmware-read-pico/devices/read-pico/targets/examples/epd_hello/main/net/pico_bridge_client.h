#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "pico_wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PICO_DISPLAY_PROFILE "read-pico-v1"

typedef struct {
    bool online;
    bool compatible;
    int protocol_version;
    bool playing;
    char mode[16];
    char shelf[16];
    int album_index;
    int album_count;
    int track_index;
    int track_count;
    int frame_ver;
    int shelf_ver;
} pico_bridge_state_t;

esp_err_t pico_bridge_cache_init(void);
void pico_bridge_cache_clear(void);
void pico_bridge_client_deinit(void);

/* Poll /api/health and verify `read-pico-v1` capability.
 * Returns ESP_ERR_NOT_SUPPORTED if bridge is online but lacks `read-pico-v1`. */
esp_err_t pico_bridge_poll_health(const pico_wifi_cfg_t *cfg, pico_bridge_state_t *out);

/* Send POST /api/cmd; battery_pct is null when the PMU reading is invalid. */
esp_err_t pico_bridge_send_cmd(const pico_wifi_cfg_t *cfg,
                               const char *action,
                               const char *shelf,
                               int album_index,
                               const char *posture,
                               bool battery_valid,
                               uint8_t battery_pct,
                               bool ext_pwr,
                               pico_bridge_state_t *out);

/* POST /api/cmd select_album with an explicit autoplay flag (true = play now, false = cue). */
esp_err_t pico_bridge_select_album(const pico_wifi_cfg_t *cfg,
                                   const char *shelf,
                                   int album_index,
                                   const char *posture,
                                   bool autoplay,
                                   bool battery_valid,
                                   uint8_t battery_pct,
                                   bool ext_pwr,
                                   pico_bridge_state_t *out);

/* Jump to track `track_index` (0-based) of the playing album (portrait "Up Next" tap). */
esp_err_t pico_bridge_play_track(const pico_wifi_cfg_t *cfg,
                                 int album_index,
                                 int track_index,
                                 const char *posture,
                                 bool battery_valid,
                                 uint8_t battery_pct,
                                 bool ext_pwr,
                                 pico_bridge_state_t *out);

/* X-Frame-Hash is 12 hex digits. */
#define PICO_FRAME_HASH_CAP 16

/* Fetch 415,872-byte 4bpp frame for `read-pico-v1`. On entry `hash` names the frame already on
 * screen ("" = always download). When the bridge still serves that frame, `*unchanged` is set, the
 * body is not downloaded and `dst` is untouched; otherwise `hash` receives the new frame's hash. */
esp_err_t pico_bridge_fetch_current_gray16(const pico_wifi_cfg_t *cfg,
                                           bool landscape,
                                           uint8_t *dst_415872,
                                           char hash[PICO_FRAME_HASH_CAP],
                                           bool *unchanged);

/* Fetch 103,968-byte 1bpp frame for `read-pico-v1` (backed by 4-slot PSRAM LRU cache). */
esp_err_t pico_bridge_fetch_shelf_mono(const pico_wifi_cfg_t *cfg,
                                       const char *shelf,
                                       int album_index,
                                       bool landscape,
                                       uint8_t *dst_103968);

#ifdef __cplusplus
}
#endif
