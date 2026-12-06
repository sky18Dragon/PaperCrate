/*
 * PaperCrate M3 End-to-End Firmware for reTerminal Sticky:
 * - Power latch + buttons + SoftAP provisioning ("PaperCrate-Setup") + NVS
 * - 2.4 GHz Wi-Fi STA link -> Mac Bridge HTTP/JSON + binary 1-bit/gray4 frames
 * - Posture FSM (Landscape=Play, Portrait=Pause, Flat=Hold, Tilt=Browse)
 * - GT911 swipe + 2-second dwell auto-play + hybrid fast-mono -> gray4 refresh
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bsp_epd.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net/bridge_client.h"
#include "net/sticky_wifi.h"
#include "posture_fsm.h"
#include "sticky_i2c1.h"
#include "sticky_power.h"
#include "sticky_touch.h"
#include "ui/epd_canvas.h"

static const char *TAG = "papercrate";

#define LOOP_PERIOD_MS      50U
#define DWELL_CONFIRM_MS    2000U
#define HEALTH_POLL_MS      2000U
#define OFFLINE_RETRY_MS    5000U
#define BATT_REFRESH_MS     15000U

static void enter_setup_portal(bool landscape, const sticky_wifi_cfg_t *existing)
{
    ESP_LOGI(TAG, "Entering SoftAP setup mode (PaperCrate-Setup)");
    epd_canvas_render_setup(landscape);
    epd_canvas_present_gray4();
    sticky_wifi_start_portal(existing);
}

void app_main(void)
{
    ESP_ERROR_CHECK(sticky_power_init());
    ESP_ERROR_CHECK(sticky_wifi_init_nvs());
    ESP_ERROR_CHECK(sticky_i2c1_init());
    if (sticky_touch_init() != ESP_OK) {
        ESP_LOGW(TAG, "GT911 touch init failed; buttons and IMU remain active");
    }
    ESP_ERROR_CHECK(epd_canvas_init());
    ESP_ERROR_CHECK(bridge_cache_init());

    uint8_t *rx_gray4 = heap_caps_malloc(BSP_EPD_GRAY4_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    uint8_t *rx_mono = heap_caps_malloc(BSP_EPD_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    if (!rx_gray4 || !rx_mono) {
        ESP_LOGE(TAG, "PSRAM frame buffer allocation failed");
        return;
    }

    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    sticky_battery_t batt = {0};
    sticky_battery_read(&batt);

    sticky_imu_sample_t imu = {0};
    for (int i = 0; i < 18; i++) {
        if (sticky_imu_read(&imu) == ESP_OK && imu.valid) {
            posture_fsm_update(&fsm, LOOP_PERIOD_MS,
                               imu.ax_g, imu.ay_g, imu.az_g,
                               imu.gx_dps, imu.gy_dps, imu.gz_dps);
        }
        vTaskDelay(pdMS_TO_TICKS(LOOP_PERIOD_MS));
    }

    bool landscape = (fsm.stable != POSTURE_PORTRAIT);

    sticky_wifi_cfg_t wifi_cfg = {0};
    esp_err_t cfg_err = sticky_wifi_load_config(&wifi_cfg);
    if (cfg_err != ESP_OK || sticky_key_up_held_at_boot()) {
        enter_setup_portal(landscape, (cfg_err == ESP_OK) ? &wifi_cfg : NULL);
    }

    char line1[96];
    char line2[96];
    snprintf(line1, sizeof(line1), "SSID: %s", wifi_cfg.ssid);
    snprintf(line2, sizeof(line2), "BRIDGE: %s:%u", wifi_cfg.host, wifi_cfg.port);
    epd_canvas_render_status(landscape, "CONNECTING WIFI...", line1, line2);
    epd_canvas_present_fast();

    if (sticky_wifi_connect(&wifi_cfg, batt.ext_power) != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi connection failed; falling back to SoftAP portal");
        enter_setup_portal(landscape, &wifi_cfg);
    }

    char ip_str[20] = {0};
    sticky_wifi_get_ip(ip_str, sizeof(ip_str));
    ESP_LOGI(TAG, "Connected IP=%s, bridge=%s:%u", ip_str, wifi_cfg.host, wifi_cfg.port);

    bridge_state_t bstate = {0};
    int last_frame_ver = -1;
    int offline_misses = 0;
    bool shown_offline = false;
    bool has_album_frame = false;
    bool last_frame_landscape = landscape;
    bool offline_overlay_dirty = false;
    bool pending_confirm = false;
    bool initial_posture_synced = false;
    int browse_idx = 0;
    uint32_t dwell_ms = 0;
    uint32_t poll_ms = HEALTH_POLL_MS; /* trigger initial sync immediately */
    uint32_t batt_ms = 0;

    for (;;) {
        bool refresh_gray4 = false;
        bool refresh_fast_browse = false;

        /* 1. Posture & tilt handling */
        if (sticky_imu_read(&imu) == ESP_OK && imu.valid) {
            posture_event_t pe = posture_fsm_update(&fsm, LOOP_PERIOD_MS,
                                                    imu.ax_g, imu.ay_g, imu.az_g,
                                                    imu.gx_dps, imu.gy_dps, imu.gz_dps);
            if (pe == POSTURE_EVT_LANDSCAPE) {
                landscape = true;
                int target_idx = pending_confirm ? browse_idx : bstate.album_index;
                pending_confirm = false;
                ESP_LOGI(TAG, "Posture -> LANDSCAPE (play idx=%d)", target_idx);
                if (bridge_client_send_cmd(&wifi_cfg, "play", "crate", target_idx,
                                           "landscape", batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                    refresh_gray4 = true;
                }
            } else if (pe == POSTURE_EVT_PORTRAIT) {
                landscape = false;
                pending_confirm = false;
                ESP_LOGI(TAG, "Posture -> PORTRAIT (pause)");
                if (bridge_client_send_cmd(&wifi_cfg, "pause", "crate", bstate.album_index,
                                           "portrait", batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                    refresh_gray4 = true;
                }
            } else if (!shown_offline &&
                       (pe == POSTURE_EVT_TILT_NEXT || pe == POSTURE_EVT_TILT_PREV) &&
                       bstate.album_count > 0) {
                if (!pending_confirm) {
                    browse_idx = bstate.album_index;
                }
                browse_idx = (pe == POSTURE_EVT_TILT_NEXT)
                    ? (browse_idx + 1) % bstate.album_count
                    : (browse_idx - 1 + bstate.album_count) % bstate.album_count;
                pending_confirm = true;
                dwell_ms = 0;
                refresh_fast_browse = true;
                ESP_LOGI(TAG, "Tilt %s -> preview idx=%d",
                         (pe == POSTURE_EVT_TILT_NEXT) ? "NEXT" : "PREV", browse_idx);
            }
        }

        /* 2. Touch swipe & tap: landscape skips track, portrait browses album sleeve */
        sticky_touch_event_t te = sticky_touch_poll(landscape);
        if (te == TOUCH_EVT_SWIPE_LEFT || te == TOUCH_EVT_SWIPE_RIGHT) {
            if (landscape) {
                pending_confirm = false;
                const char *track_cmd = (te == TOUCH_EVT_SWIPE_LEFT) ? "next_track" : "prev_track";
                ESP_LOGI(TAG, "Landscape swipe %s -> %s",
                         (te == TOUCH_EVT_SWIPE_LEFT) ? "LEFT" : "RIGHT", track_cmd);
                if (bridge_client_send_cmd(&wifi_cfg, track_cmd, "crate", bstate.album_index,
                                           posture_name(fsm.stable), batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                    refresh_gray4 = true;
                }
            } else if (!shown_offline && bstate.album_count > 0) {
                if (!pending_confirm) {
                    browse_idx = bstate.album_index;
                }
                browse_idx = (te == TOUCH_EVT_SWIPE_LEFT)
                    ? (browse_idx + 1) % bstate.album_count
                    : (browse_idx - 1 + bstate.album_count) % bstate.album_count;
                pending_confirm = true;
                dwell_ms = 0;
                refresh_fast_browse = true;
                ESP_LOGI(TAG, "Portrait swipe %s -> preview album idx=%d",
                         (te == TOUCH_EVT_SWIPE_LEFT) ? "LEFT" : "RIGHT", browse_idx);
            }
        } else if (te == TOUCH_EVT_TAP && pending_confirm) {
            pending_confirm = false;
            if (bridge_client_send_cmd(&wifi_cfg, "select_album", "crate", browse_idx,
                                       posture_name(fsm.stable), batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                refresh_gray4 = true;
            }
        }

        /* 3. Physical buttons */
        sticky_key_event_t ke = sticky_keys_poll(LOOP_PERIOD_MS);
        if (ke == KEY_EVT_UP_DOWN_HOLD_2S) {
            enter_setup_portal(landscape, &wifi_cfg);
        } else if (ke == KEY_EVT_AI_LONG_2S) {
            epd_canvas_render_sleep(landscape);
            epd_canvas_present_fast();
            sticky_enter_deep_sleep();
        } else if (ke == KEY_EVT_AI_SHORT) {
            pending_confirm = false;
            refresh_gray4 = true;
            poll_ms = shown_offline ? OFFLINE_RETRY_MS : HEALTH_POLL_MS;
        } else if (!shown_offline &&
                   (ke == KEY_EVT_UP_SHORT || ke == KEY_EVT_DOWN_SHORT) &&
                   bstate.album_count > 0) {
            if (!pending_confirm) {
                browse_idx = bstate.album_index;
            }
            browse_idx = (ke == KEY_EVT_DOWN_SHORT)
                ? (browse_idx + 1) % bstate.album_count
                : (browse_idx - 1 + bstate.album_count) % bstate.album_count;
            pending_confirm = true;
            dwell_ms = 0;
            refresh_fast_browse = true;
            ESP_LOGI(TAG, "Key %s -> preview album idx=%d",
                     (ke == KEY_EVT_DOWN_SHORT) ? "DOWN" : "UP", browse_idx);
        }

        /* 4. 2-second dwell auto-confirm */
        if (pending_confirm) {
            dwell_ms += LOOP_PERIOD_MS;
            if (dwell_ms >= DWELL_CONFIRM_MS) {
                pending_confirm = false;
                if (bridge_client_send_cmd(&wifi_cfg, "select_album", "crate", browse_idx,
                                           posture_name(fsm.stable), batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                    refresh_gray4 = true;
                }
            }
        }

        /* 5. Periodic health sync with Mac bridge */
        poll_ms += LOOP_PERIOD_MS;
        uint32_t interval = shown_offline ? OFFLINE_RETRY_MS : HEALTH_POLL_MS;
        if (!pending_confirm && poll_ms >= interval) {
            poll_ms = 0;
            if (bridge_client_poll_health(&wifi_cfg, &bstate) == ESP_OK && bstate.online) {
                offline_misses = 0;
                if (!initial_posture_synced) {
                    initial_posture_synced = true;
                    if (fsm.stable == POSTURE_LANDSCAPE && !bstate.playing) {
                        ESP_LOGI(TAG, "Boot landscape sync -> play album %d", bstate.album_index);
                        if (bridge_client_send_cmd(&wifi_cfg, "play", "crate", bstate.album_index,
                                                   "landscape", batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                            refresh_gray4 = true;
                        }
                    } else if (fsm.stable == POSTURE_PORTRAIT && bstate.playing) {
                        ESP_LOGI(TAG, "Boot portrait sync -> pause");
                        if (bridge_client_send_cmd(&wifi_cfg, "pause", "crate", bstate.album_index,
                                                   "portrait", batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                            refresh_gray4 = true;
                        }
                    } else {
                        bridge_client_send_cmd(&wifi_cfg, "heartbeat", "crate", bstate.album_index,
                                               posture_name(fsm.stable), batt.soc_pct, batt.ext_power, &bstate);
                    }
                }
                if (shown_offline || offline_overlay_dirty || !has_album_frame ||
                    landscape != last_frame_landscape || bstate.frame_ver != last_frame_ver) {
                    shown_offline = false;
                    refresh_gray4 = true;
                }
            } else {
                offline_misses++;
                if (offline_misses >= 3 && !shown_offline) {
                    shown_offline = true;
                    if (has_album_frame) {
                        ESP_LOGW(TAG, "Bridge offline; keeping current album frame with OFFLINE status");
                        epd_canvas_overlay_offline(last_frame_landscape);
                        offline_overlay_dirty = true;
                        epd_canvas_present_gray4();
                    } else {
                        snprintf(line1, sizeof(line1), "STICKY IP: %s", ip_str);
                        snprintf(line2, sizeof(line2), "TARGET: HTTP://%s:%u", wifi_cfg.host, wifi_cfg.port);
                        epd_canvas_render_status(landscape, "WAITING FOR MAC BRIDGE", line1, line2);
                        epd_canvas_present_fast();
                    }
                }
            }
        }

        /* 6. Execute chosen EPD update */
        if (refresh_fast_browse) {
            if (bridge_client_fetch_shelf_mono(&wifi_cfg, "crate", browse_idx, landscape, rx_mono) == ESP_OK) {
                epd_canvas_blit_raw_mono(rx_mono, false);
            }
        } else if (refresh_gray4) {
            if (bridge_client_fetch_current_gray4(&wifi_cfg, landscape, rx_gray4) == ESP_OK) {
                if (epd_canvas_blit_raw_gray4(rx_gray4) == ESP_OK) {
                    last_frame_ver = bstate.frame_ver;
                    has_album_frame = true;
                    last_frame_landscape = landscape;
                    offline_overlay_dirty = false;
                    shown_offline = false;
                    offline_misses = 0;
                }
            }
        }

        /* 7. Battery & Wi-Fi power-save check */
        batt_ms += LOOP_PERIOD_MS;
        if (batt_ms >= BATT_REFRESH_MS) {
            batt_ms = 0;
            bool prev_ext = batt.ext_power;
            sticky_battery_read(&batt);
            if (batt.ext_power != prev_ext) {
                sticky_wifi_set_power_save(batt.ext_power);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(LOOP_PERIOD_MS));
    }
}
