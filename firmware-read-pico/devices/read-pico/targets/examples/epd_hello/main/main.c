/*
 * PaperCrate Application Firmware for MindReset Read Pico ("小纸 Pico"):
 * - Factory VCOM check (`read_pico_init` + `read_pico_pmu_vcom_get`)
 * - SoftAP provisioning ("PaperCrate-Setup") + NVS
 * - 2.4 GHz Wi-Fi STA -> Mac Bridge HTTP/JSON + `read-pico-v1` gray16/mono frames
 * - Dedicated SC7A20H accelerometer-only posture FSM (tilt disabled in v1)
 * - CST836U swipe/tap + bezel KEY1/KEY2/KEY3 + 2s dwell auto-play
 * - CW32L010 PMU telemetry & light-sleep without pausing Mac playback
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bsp_epd.h"
#include "drivers/pico_input.h"
#include "drivers/pico_power.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mono_expand.h"
#include "net/pico_bridge_client.h"
#include "net/pico_wifi.h"
#include "posture_fsm.h"
#include "read_pico_init.h"
#include "ui/pico_canvas.h"

static const char *TAG = "papercrate_pico";

#define LOOP_PERIOD_MS      50U
#define DWELL_CONFIRM_MS    2000U
#define HEALTH_POLL_MS      2000U
#define OFFLINE_RETRY_MS    5000U
#define BATT_REFRESH_MS     15000U
#define HEAP_LOG_MS         60000U

static void log_heap_telemetry(const char *stage)
{
    size_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "Heap[%s]: internal_free=%u B, psram_free=%u B",
             stage, (unsigned)int_free, (unsigned)psram_free);
}

static void enter_setup_portal(bool landscape, const pico_wifi_cfg_t *existing)
{
    ESP_LOGI(TAG, "Entering SoftAP setup mode (PaperCrate-Setup)");
    pico_canvas_render_setup(landscape);
    pico_canvas_present_gray16(true);
    bsp_epd_poweroff_rails();
    pico_wifi_start_portal(existing);
}

static void connect_wifi_or_portal(bool landscape, const pico_wifi_cfg_t *cfg, bool ext_power, char *ip_buf, size_t ip_cap)
{
    char line1[96];
    char line2[96];
    snprintf(line1, sizeof(line1), "SSID: %s", cfg->ssid);
    snprintf(line2, sizeof(line2), "BRIDGE: %s:%u", cfg->host, cfg->port);
    pico_canvas_render_status(landscape, "CONNECTING WIFI...", line1, line2);
    pico_canvas_present_gray16(true);

    if (pico_wifi_connect(cfg, ext_power) != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi connection failed; falling back to SoftAP portal");
        enter_setup_portal(landscape, cfg);
    }
    pico_wifi_get_ip(ip_buf, ip_cap);
}

void app_main(void)
{
    ESP_ERROR_CHECK(pico_wifi_init_nvs());
    ESP_ERROR_CHECK(bsp_epd_init());

    int vcom_mv = 0;
    if (!bsp_epd_vcom_loaded(&vcom_mv)) {
        ESP_LOGE(TAG, "Factory VCOM not loaded from CW32L010 PMU; refusing panel updates");
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    ESP_LOGI(TAG, "Read Pico PaperCrate boot: vcom=%d mV", vcom_mv);

    read_pico_handle_t *hw = bsp_epd_hw();
    ESP_ERROR_CHECK(pico_canvas_init());
    ESP_ERROR_CHECK(pico_bridge_cache_init());
    ESP_ERROR_CHECK(pico_power_init(hw));

    uint8_t *rx_gray16 = heap_caps_malloc(BSP_EPD_GRAY16_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    uint8_t *rx_mono = heap_caps_malloc(BSP_EPD_MONO_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    if (!rx_gray16 || !rx_mono) {
        ESP_LOGE(TAG, "PSRAM frame buffer allocation failed");
        return;
    }

    if (hw && hw->sensor_ready) {
        read_pico_sensor_wake(hw->sensor);
    }

    pico_battery_t batt = {0};
    (void)pico_power_read_battery(hw, &batt);
    ESP_LOGI(TAG, "PMU boot: valid=%d soc=%u%% batt=%umV ext_pwr=%d",
             batt.valid, batt.soc_pct, batt.battery_mv, batt.ext_power);

    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    if (hw && hw->sensor_ready) {
        sc7a20h_sample_t acc = {0};
        for (int i = 0; i < 24; i++) {
            bool ok = (read_pico_accel_read(hw->sensor, &acc) == ESP_OK);
            float ax = ok ? ((float)acc.x_mg / 1000.0f) : 0.0f;
            float ay = ok ? ((float)acc.y_mg / 1000.0f) : 0.0f;
            float az = ok ? ((float)acc.z_mg / 1000.0f) : 0.0f;
            posture_fsm_update_accel_only(&fsm, LOOP_PERIOD_MS, ax, ay, az, ok);
            if (i == 0 && ok) {
                ESP_LOGI(TAG, "SC7A20H initial device frame: X=%dmg Y=%dmg Z=%dmg",
                         acc.x_mg, acc.y_mg, acc.z_mg);
            }
            if (fsm.stable != POSTURE_UNKNOWN) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(LOOP_PERIOD_MS));
        }
    }

    bool landscape = (fsm.stable == POSTURE_LANDSCAPE);
    bool landscape_flip_180 = (landscape && fsm.landscape_flip_180);
    pico_canvas_set_flip180(landscape && landscape_flip_180);
    bool boot_key2 = hw && hw->touch_ready && pico_input_key2_held_at_boot(hw->touch);
    ESP_LOGI(TAG, "Boot posture=%s (landscape=%d flip180=%d) boot_key2=%d",
             posture_name(fsm.stable), landscape, landscape_flip_180, boot_key2);
    log_heap_telemetry("pre_wifi");

    pico_wifi_cfg_t wifi_cfg = {0};
    esp_err_t cfg_err = pico_wifi_load_config(&wifi_cfg);
    if (cfg_err != ESP_OK || boot_key2) {
        enter_setup_portal(landscape, (cfg_err == ESP_OK) ? &wifi_cfg : NULL);
    }

    char ip_str[20] = {0};
    connect_wifi_or_portal(landscape, &wifi_cfg, batt.ext_power, ip_str, sizeof(ip_str));
    ESP_LOGI(TAG, "Connected IP=%s, bridge=%s:%u", ip_str, wifi_cfg.host, wifi_cfg.port);
    log_heap_telemetry("post_wifi");

    pico_bridge_state_t bstate = {0};
    int last_frame_ver = -1;
    int offline_misses = 0;
    bool shown_offline = false;
    bool shown_incompatible = false;
    bool had_first_frame = false;
    bool pending_confirm = false;
    bool initial_posture_synced = false;
    int browse_idx = 0;
    uint32_t dwell_ms = 0;
    uint32_t poll_ms = HEALTH_POLL_MS;
    uint32_t batt_ms = 0;
    uint32_t heap_ms = 0;

    for (;;) {
        bool refresh_gray16 = false;
        bool force_gc16 = false;
        bool refresh_fast_browse = false;

        /* 0. PMU power key -> lock/light-sleep (never sends pause to Mac) */
        if (pico_power_poll_sleep_key(hw)) {
            pico_canvas_render_sleep(landscape);
            pico_canvas_present_gray16(true);
            pico_power_enter_light_sleep(hw);

            /* Woke up: reconnect Wi-Fi and force fresh sync + redraw */
            (void)pico_power_read_battery(hw, &batt);
            connect_wifi_or_portal(landscape, &wifi_cfg, batt.ext_power, ip_str, sizeof(ip_str));
            last_frame_ver = -1;
            offline_misses = 0;
            shown_offline = false;
            shown_incompatible = false;
            had_first_frame = false;
            poll_ms = HEALTH_POLL_MS;
            log_heap_telemetry("wake_wifi");
            continue;
        }

        /* 1. Accelerometer-only posture FSM */
        if (hw && hw->sensor_ready) {
            sc7a20h_sample_t acc = {0};
            bool ok = (read_pico_accel_read(hw->sensor, &acc) == ESP_OK);
            float ax = ok ? ((float)acc.x_mg / 1000.0f) : 0.0f;
            float ay = ok ? ((float)acc.y_mg / 1000.0f) : 0.0f;
            float az = ok ? ((float)acc.z_mg / 1000.0f) : 0.0f;
            posture_event_t pe = posture_fsm_update_accel_only(&fsm, LOOP_PERIOD_MS, ax, ay, az, ok);

            if (pe == POSTURE_EVT_LANDSCAPE) {
                bool was_landscape = landscape;
                landscape = true;
                landscape_flip_180 = fsm.landscape_flip_180;
                pico_canvas_set_flip180(landscape_flip_180);
                int target_idx = pending_confirm ? browse_idx : bstate.album_index;
                pending_confirm = false;
                ESP_LOGI(TAG, "Posture -> LANDSCAPE (flip180=%d X=%dmg Y=%dmg Z=%dmg idx=%d)",
                         landscape_flip_180, acc.x_mg, acc.y_mg, acc.z_mg, target_idx);
                if (bstate.compatible) {
                    if (!was_landscape) {
                        if (pico_bridge_send_cmd(&wifi_cfg, "play", "crate", target_idx, "landscape",
                                                 batt.valid, batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                            refresh_gray16 = true;
                        }
                    } else {
                        refresh_gray16 = true;
                        force_gc16 = true;
                    }
                }
            } else if (pe == POSTURE_EVT_PORTRAIT) {
                landscape = false;
                landscape_flip_180 = false;
                pico_canvas_set_flip180(false);
                pending_confirm = false;
                ESP_LOGI(TAG, "Posture -> PORTRAIT (pause, X=%dmg Y=%dmg Z=%dmg)",
                         acc.x_mg, acc.y_mg, acc.z_mg);
                if (bstate.compatible &&
                    pico_bridge_send_cmd(&wifi_cfg, "pause", "crate", bstate.album_index, "portrait",
                                         batt.valid, batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                    refresh_gray16 = true;
                }
            }
        }

        /* 2. Touch swipe / tap & bezel KEY1/KEY2/KEY3 */
        pico_input_event_t ie = (hw && hw->touch_ready)
            ? pico_input_poll(hw->touch, landscape, landscape_flip_180, LOOP_PERIOD_MS)
            : PICO_INPUT_NONE;

        if (ie == PICO_INPUT_KEY2_LONG) {
            enter_setup_portal(landscape, &wifi_cfg);
        } else if (ie == PICO_INPUT_KEY2_SHORT) {
            pending_confirm = false;
            refresh_gray16 = true;
            force_gc16 = true;
        } else if ((ie == PICO_INPUT_KEY1_SHORT || ie == PICO_INPUT_KEY3_SHORT) && bstate.album_count > 0) {
            if (!pending_confirm) browse_idx = bstate.album_index;
            browse_idx = (ie == PICO_INPUT_KEY3_SHORT)
                ? (browse_idx + 1) % bstate.album_count
                : (browse_idx - 1 + bstate.album_count) % bstate.album_count;
            pending_confirm = true;
            dwell_ms = 0;
            refresh_fast_browse = true;
            ESP_LOGI(TAG, "Bezel %s -> preview idx=%d",
                     (ie == PICO_INPUT_KEY3_SHORT) ? "KEY3" : "KEY1", browse_idx);
        } else if (ie == PICO_INPUT_SWIPE_LEFT || ie == PICO_INPUT_SWIPE_RIGHT) {
            if (landscape) {
                pending_confirm = false;
                const char *track_cmd = (ie == PICO_INPUT_SWIPE_LEFT) ? "next_track" : "prev_track";
                ESP_LOGI(TAG, "Landscape swipe -> %s", track_cmd);
                if (pico_bridge_send_cmd(&wifi_cfg, track_cmd, "crate", bstate.album_index,
                                         posture_name(fsm.stable), batt.valid, batt.soc_pct,
                                         batt.ext_power, &bstate) == ESP_OK) {
                    refresh_gray16 = true;
                }
            } else if (bstate.album_count > 0) {
                if (!pending_confirm) browse_idx = bstate.album_index;
                browse_idx = (ie == PICO_INPUT_SWIPE_LEFT)
                    ? (browse_idx + 1) % bstate.album_count
                    : (browse_idx - 1 + bstate.album_count) % bstate.album_count;
                pending_confirm = true;
                dwell_ms = 0;
                refresh_fast_browse = true;
                ESP_LOGI(TAG, "Portrait swipe -> preview idx=%d", browse_idx);
            }
        } else if (ie == PICO_INPUT_TAP && pending_confirm) {
            pending_confirm = false;
            if (pico_bridge_send_cmd(&wifi_cfg, "select_album", "crate", browse_idx,
                                     posture_name(fsm.stable), batt.valid, batt.soc_pct,
                                     batt.ext_power, &bstate) == ESP_OK) {
                refresh_gray16 = true;
            }
        }

        /* 3. 2-second dwell auto-confirm */
        if (pending_confirm) {
            dwell_ms += LOOP_PERIOD_MS;
            if (dwell_ms >= DWELL_CONFIRM_MS) {
                pending_confirm = false;
                if (pico_bridge_send_cmd(&wifi_cfg, "select_album", "crate", browse_idx,
                                         posture_name(fsm.stable), batt.valid, batt.soc_pct,
                                         batt.ext_power, &bstate) == ESP_OK) {
                    refresh_gray16 = true;
                }
            }
        }

        /* 4. Periodic health & profile capability sync */
        poll_ms += LOOP_PERIOD_MS;
        uint32_t interval = (shown_offline || shown_incompatible) ? OFFLINE_RETRY_MS : HEALTH_POLL_MS;
        if (!pending_confirm && poll_ms >= interval) {
            poll_ms = 0;
            esp_err_t herr = pico_bridge_poll_health(&wifi_cfg, &bstate);
            if (herr == ESP_OK && bstate.online && bstate.compatible) {
                offline_misses = 0;
                if (!initial_posture_synced) {
                    initial_posture_synced = true;
                    if (fsm.stable == POSTURE_LANDSCAPE && !bstate.playing) {
                        if (pico_bridge_send_cmd(&wifi_cfg, "play", "crate", bstate.album_index,
                                                 "landscape", batt.valid, batt.soc_pct,
                                                 batt.ext_power, &bstate) == ESP_OK) {
                            refresh_gray16 = true;
                        }
                    } else if (fsm.stable == POSTURE_PORTRAIT && bstate.playing) {
                        if (pico_bridge_send_cmd(&wifi_cfg, "pause", "crate", bstate.album_index,
                                                 "portrait", batt.valid, batt.soc_pct,
                                                 batt.ext_power, &bstate) == ESP_OK) {
                            refresh_gray16 = true;
                        }
                    } else {
                        (void)pico_bridge_send_cmd(&wifi_cfg, "heartbeat", "crate", bstate.album_index,
                                                   posture_name(fsm.stable), batt.valid, batt.soc_pct,
                                                   batt.ext_power, &bstate);
                    }
                }
                if (shown_offline || shown_incompatible || !had_first_frame || bstate.frame_ver != last_frame_ver) {
                    shown_offline = false;
                    shown_incompatible = false;
                    refresh_gray16 = true;
                }
            } else if (herr == ESP_ERR_NOT_SUPPORTED) {
                offline_misses = 0;
                if (!shown_incompatible) {
                    shown_incompatible = true;
                    char l1[96];
                    char l2[96];
                    snprintf(l1, sizeof(l1), "BRIDGE MISSING PROFILE: %s", PICO_DISPLAY_PROFILE);
                    snprintf(l2, sizeof(l2), "UPDATE MAC BRIDGE ON %s:%u", wifi_cfg.host, wifi_cfg.port);
                    pico_canvas_render_status(landscape, "INCOMPATIBLE BRIDGE", l1, l2);
                    pico_canvas_present_gray16(true);
                }
            } else {
                offline_misses++;
                if (offline_misses >= 3 && !shown_offline) {
                    shown_offline = true;
                    pico_canvas_render_offline_overlay(landscape, ip_str, wifi_cfg.host, wifi_cfg.port);
                    pico_canvas_present_gray16(false);
                }
            }
        }

        /* 5. Execute chosen EPD update */
        if (refresh_fast_browse && bstate.compatible) {
            if (pico_bridge_fetch_shelf_mono(&wifi_cfg, "crate", browse_idx, landscape, rx_mono) == ESP_OK) {
                if (landscape && landscape_flip_180) {
                    pico_mono_rotate_180(rx_mono, BSP_EPD_MONO_FRAME_BYTES);
                }
                pico_canvas_blit_raw_mono(rx_mono, false);
            }
        } else if (refresh_gray16 && bstate.compatible) {
            if (pico_bridge_fetch_current_gray16(&wifi_cfg, landscape, rx_gray16) == ESP_OK) {
                last_frame_ver = bstate.frame_ver;
                pico_canvas_blit_raw_gray16(rx_gray16, force_gc16 || !had_first_frame);
                had_first_frame = true;
            }
        }

        /* 6. Idle EPD HV rail power-off after 8s */
        pico_canvas_tick_idle(esp_timer_get_time() / 1000);

        /* 7. Battery & heap telemetry */
        batt_ms += LOOP_PERIOD_MS;
        if (batt_ms >= BATT_REFRESH_MS) {
            batt_ms = 0;
            bool prev_ext = batt.ext_power;
            (void)pico_power_read_battery(hw, &batt);
            if (batt.ext_power != prev_ext) {
                pico_wifi_set_power_save(batt.ext_power);
            }
        }

        heap_ms += LOOP_PERIOD_MS;
        if (heap_ms >= HEAP_LOG_MS) {
            heap_ms = 0;
            log_heap_telemetry("periodic");
        }

        vTaskDelay(pdMS_TO_TICKS(LOOP_PERIOD_MS));
    }
}
