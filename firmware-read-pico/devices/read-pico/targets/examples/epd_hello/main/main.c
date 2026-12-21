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
#include <stdlib.h>
#include <string.h>

#include "bsp_epd.h"
#include "core/pico_power_policy.h"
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

#define LOOP_PERIOD_MS      PICO_LOOP_ACTIVE_MS
#define DWELL_CONFIRM_MS    2000U
#define BATT_REFRESH_MS     15000U
#define HEAP_LOG_MS         60000U

#define PICO_NOTIFY_PMU_BIT   (1U << 0)
#define PICO_NOTIFY_TOUCH_BIT (1U << 1)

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
    pico_bridge_client_deinit();
    pico_canvas_render_setup(landscape);
    pico_canvas_present_gray16(true);
    bsp_epd_poweroff_rails();
    pico_wifi_start_portal(existing);
}

static void connect_wifi(bool landscape, const pico_wifi_cfg_t *cfg, bool ext_power, bool portal_on_fail,
                         char *ip_buf, size_t ip_cap)
{
    char line1[96];
    char line2[96];
    snprintf(line1, sizeof(line1), "SSID: %s", cfg->ssid);
    snprintf(line2, sizeof(line2), "BRIDGE: %s:%u", cfg->host, cfg->port);
    pico_canvas_render_status(landscape, "CONNECTING WIFI...", line1, line2);
    pico_canvas_present_gray16(true);

    if (pico_wifi_connect(cfg, ext_power) != ESP_OK) {
        if (portal_on_fail) {
            ESP_LOGW(TAG, "Wi-Fi connection failed; falling back to SoftAP portal");
            enter_setup_portal(landscape, cfg);
        }
        ESP_LOGW(TAG, "Wi-Fi unavailable; reconnecting in background");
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
    if (pico_power_irq_init(xTaskGetCurrentTaskHandle(), PICO_NOTIFY_PMU_BIT) != ESP_OK) {
        ESP_LOGW(TAG, "IOE_INT IRQ init failed; power key falls back to level check");
    }
    if (hw && hw->touch_ready &&
        pico_input_irq_init(xTaskGetCurrentTaskHandle(), PICO_NOTIFY_TOUCH_BIT) != ESP_OK) {
        ESP_LOGW(TAG, "TP_INT IRQ init failed; touch falls back to loop polling");
    }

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
    pico_power_set_ext_power(batt.ext_power);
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
    connect_wifi(landscape, &wifi_cfg, batt.ext_power, true, ip_str, sizeof(ip_str));
    ESP_LOGI(TAG, "Connected IP=%s, bridge=%s:%u", ip_str, wifi_cfg.host, wifi_cfg.port);
    log_heap_telemetry("post_wifi");

    pico_bridge_state_t bstate = {0};
    pico_power_policy_t pwr_policy;
    pico_power_policy_init(&pwr_policy);
    int64_t last_loop_ms = esp_timer_get_time() / 1000;
    int last_reported_batt_pct = -1;
    bool last_reported_ext_pwr = batt.ext_power;
    int last_frame_ver = -1;
    int offline_misses = 0;
    bool shown_offline = false;
    bool shown_incompatible = false;
    bool had_first_frame = false;
    bool retry_gray16 = false;
    bool retry_full_refresh = false;
    bool pending_confirm = false;
    bool posture_synced = false; /* false: reconcile playback with the posture after the next health poll */
    int browse_idx = 0;
    int browse_shelf_ver = 0;
    int64_t preview_visible_us = 0;
    uint32_t poll_ms = PICO_HEALTH_POLL_ACTIVE_MS;
    uint32_t batt_ms = 0;
    uint32_t heap_ms = 0;

    for (;;) {
        int64_t now_ms = esp_timer_get_time() / 1000;
        int64_t delta_ms = now_ms - last_loop_ms;
        last_loop_ms = now_ms;
        uint32_t dt_ms = (delta_ms < 1) ? 1U : ((delta_ms > 5000) ? 5000U : (uint32_t)delta_ms);

        bool refresh_gray16 = false;
        bool force_gc16 = false;
        bool refresh_fast_browse = false;

        /* 0. PMU power key -> lock/light-sleep (never sends pause to Mac) */
        if (pico_power_ioe_irq_pending() && pico_power_poll_sleep_key(hw)) {
            pico_canvas_render_sleep(landscape);
            pico_canvas_present_gray16(true);
            pico_bridge_client_deinit();
            (void)pico_power_enter_light_sleep(hw, false);

            /* Woke up: reconnect Wi-Fi and force fresh sync + redraw */
            (void)pico_power_read_battery(hw, &batt);
            pico_power_set_ext_power(batt.ext_power);
            /* These credentials worked before sleep: treat a failure as an outage, not a setup problem. */
            connect_wifi(landscape, &wifi_cfg, batt.ext_power, false, ip_str, sizeof(ip_str));
            last_frame_ver = -1;
            offline_misses = 0;
            shown_offline = false;
            shown_incompatible = false;
            had_first_frame = false;
            poll_ms = PICO_HEALTH_POLL_ACTIVE_MS;
            pico_power_policy_mark_activity(&pwr_policy);
            last_loop_ms = esp_timer_get_time() / 1000;
            log_heap_telemetry("wake_wifi");
            continue;
        }

        if (pending_confirm && browse_shelf_ver != bstate.shelf_ver) {
            pending_confirm = false;
            refresh_fast_browse = false;
            refresh_gray16 = true;
        }

        /* 1. Accelerometer-only posture FSM */
        if (hw && hw->sensor_ready) {
            sc7a20h_sample_t acc = {0};
            bool ok = (read_pico_accel_read(hw->sensor, &acc) == ESP_OK);
            float ax = ok ? ((float)acc.x_mg / 1000.0f) : 0.0f;
            float ay = ok ? ((float)acc.y_mg / 1000.0f) : 0.0f;
            float az = ok ? ((float)acc.z_mg / 1000.0f) : 0.0f;
            posture_event_t pe = posture_fsm_update_accel_only(&fsm, dt_ms, ax, ay, az, ok);
            (void)pico_power_policy_on_accel(&pwr_policy, acc.x_mg, acc.y_mg, acc.z_mg, ok);

            if (pe == POSTURE_EVT_LANDSCAPE) {
                bool was_landscape = landscape;
                landscape = true;
                landscape_flip_180 = fsm.landscape_flip_180;
                pico_canvas_set_flip180(landscape_flip_180);
                pico_power_policy_mark_activity(&pwr_policy);
                retry_gray16 = true;
                retry_full_refresh = true;
                int target_idx = pending_confirm ? browse_idx : bstate.album_index;
                const char *action = pending_confirm ? "select_album" : "play";
                pending_confirm = false;
                ESP_LOGI(TAG, "Posture -> LANDSCAPE (flip180=%d X=%dmg Y=%dmg Z=%dmg idx=%d)",
                         landscape_flip_180, acc.x_mg, acc.y_mg, acc.z_mg, target_idx);
                if (!was_landscape) {
                    posture_synced = false;
                }
                if (bstate.compatible) {
                    if (!was_landscape) {
                        if (pico_bridge_send_cmd(&wifi_cfg, action, "crate", target_idx, "landscape",
                                                 batt.valid, batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                            posture_synced = true;
                            last_reported_batt_pct = batt.valid ? (int)batt.soc_pct : -1;
                            last_reported_ext_pwr = batt.ext_power;
                            refresh_gray16 = true;
                            force_gc16 = true;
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
                pico_power_policy_mark_activity(&pwr_policy);
                pending_confirm = false;
                retry_gray16 = true;
                retry_full_refresh = true;
                ESP_LOGI(TAG, "Posture -> PORTRAIT (pause, X=%dmg Y=%dmg Z=%dmg)",
                         acc.x_mg, acc.y_mg, acc.z_mg);
                posture_synced = false;
                if (bstate.compatible &&
                    pico_bridge_send_cmd(&wifi_cfg, "pause", "crate", bstate.album_index, "portrait",
                                         batt.valid, batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                    posture_synced = true;
                    last_reported_batt_pct = batt.valid ? (int)batt.soc_pct : -1;
                    last_reported_ext_pwr = batt.ext_power;
                    refresh_gray16 = true;
                    force_gc16 = true;
                }
            }
        }

        /* 2. Touch swipe / tap & bezel KEY1/KEY2/KEY3 */
        pico_input_event_t ie = (hw && hw->touch_ready)
            ? pico_input_poll(hw->touch, landscape, landscape_flip_180, dt_ms)
            : PICO_INPUT_NONE;
        if (ie != PICO_INPUT_NONE || pico_input_is_active()) {
            pico_power_policy_mark_activity(&pwr_policy);
        }

        if (ie == PICO_INPUT_KEY2_LONG) {
            enter_setup_portal(landscape, &wifi_cfg);
        } else if (ie == PICO_INPUT_KEY2_SHORT) {
            pending_confirm = false;
            refresh_gray16 = true;
            force_gc16 = true;
        } else if ((ie == PICO_INPUT_KEY1_SHORT || ie == PICO_INPUT_KEY3_SHORT) && bstate.album_count > 0) {
            if (!pending_confirm) {
                browse_idx = bstate.album_index;
                browse_shelf_ver = bstate.shelf_ver;
            }
            browse_idx = (ie == PICO_INPUT_KEY3_SHORT)
                ? (browse_idx + 1) % bstate.album_count
                : (browse_idx < 0 ? bstate.album_count - 1 : (browse_idx - 1 + bstate.album_count) % bstate.album_count);
            pending_confirm = true;
            preview_visible_us = 0;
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
                    last_reported_batt_pct = batt.valid ? (int)batt.soc_pct : -1;
                    last_reported_ext_pwr = batt.ext_power;
                    refresh_gray16 = true;
                }
            } else if (bstate.album_count > 0) {
                if (!pending_confirm) {
                    browse_idx = bstate.album_index;
                    browse_shelf_ver = bstate.shelf_ver;
                }
                browse_idx = (ie == PICO_INPUT_SWIPE_LEFT)
                    ? (browse_idx + 1) % bstate.album_count
                    : (browse_idx < 0 ? bstate.album_count - 1 : (browse_idx - 1 + bstate.album_count) % bstate.album_count);
                pending_confirm = true;
                preview_visible_us = 0;
                refresh_fast_browse = true;
                ESP_LOGI(TAG, "Portrait swipe -> preview idx=%d", browse_idx);
            }
        } else if (ie == PICO_INPUT_TAP && pending_confirm && preview_visible_us > 0) {
            pending_confirm = false;
            if (pico_bridge_send_cmd(&wifi_cfg, "select_album", "crate", browse_idx,
                                     posture_name(fsm.stable), batt.valid, batt.soc_pct,
                                     batt.ext_power, &bstate) == ESP_OK) {
                last_reported_batt_pct = batt.valid ? (int)batt.soc_pct : -1;
                last_reported_ext_pwr = batt.ext_power;
                refresh_gray16 = true;
            }
        }

        /* 3. 2-second dwell auto-confirm */
        if (pending_confirm && browse_shelf_ver != bstate.shelf_ver) {
            pending_confirm = false;
            refresh_fast_browse = false;
            refresh_gray16 = true;
        }

        if (pending_confirm && preview_visible_us > 0 &&
            esp_timer_get_time() - preview_visible_us >= DWELL_CONFIRM_MS * 1000LL) {
            pending_confirm = false;
            if (pico_bridge_send_cmd(&wifi_cfg, "select_album", "crate", browse_idx,
                                     posture_name(fsm.stable), batt.valid, batt.soc_pct,
                                     batt.ext_power, &bstate) == ESP_OK) {
                last_reported_batt_pct = batt.valid ? (int)batt.soc_pct : -1;
                last_reported_ext_pwr = batt.ext_power;
                refresh_gray16 = true;
            }
        }

        /* 4. Adaptive health & profile capability sync */
        poll_ms += dt_ms;
        uint32_t interval = pico_power_policy_health_interval_ms(
            &pwr_policy, fsm.stable, shown_offline || shown_incompatible, offline_misses);
        if (!pending_confirm && poll_ms >= interval) {
            poll_ms = 0;
            esp_err_t herr = pico_bridge_poll_health(&wifi_cfg, &bstate);
            if (herr == ESP_OK && bstate.online && bstate.compatible) {
                offline_misses = 0;
                if (!posture_synced) {
                    if (fsm.stable == POSTURE_LANDSCAPE && !bstate.playing) {
                        if (pico_bridge_send_cmd(&wifi_cfg, "play", "crate", bstate.album_index,
                                                 "landscape", batt.valid, batt.soc_pct,
                                                 batt.ext_power, &bstate) == ESP_OK) {
                            posture_synced = true;
                            last_reported_batt_pct = batt.valid ? (int)batt.soc_pct : -1;
                            last_reported_ext_pwr = batt.ext_power;
                            refresh_gray16 = true;
                        }
                    } else if (fsm.stable == POSTURE_PORTRAIT && bstate.playing) {
                        if (pico_bridge_send_cmd(&wifi_cfg, "pause", "crate", bstate.album_index,
                                                 "portrait", batt.valid, batt.soc_pct,
                                                 batt.ext_power, &bstate) == ESP_OK) {
                            posture_synced = true;
                            last_reported_batt_pct = batt.valid ? (int)batt.soc_pct : -1;
                            last_reported_ext_pwr = batt.ext_power;
                            refresh_gray16 = true;
                        }
                    } else {
                        posture_synced = true;
                        if (pico_bridge_send_cmd(&wifi_cfg, "heartbeat", "crate", bstate.album_index,
                                                 posture_name(fsm.stable), batt.valid, batt.soc_pct,
                                                 batt.ext_power, &bstate) == ESP_OK) {
                            last_reported_batt_pct = batt.valid ? (int)batt.soc_pct : -1;
                            last_reported_ext_pwr = batt.ext_power;
                        }
                    }
                }
                if (shown_offline || shown_incompatible || retry_gray16 ||
                    !had_first_frame || bstate.frame_ver != last_frame_ver) {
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
                    pico_wifi_get_ip(ip_str, sizeof(ip_str));
                    pico_canvas_render_offline_overlay(landscape, ip_str, wifi_cfg.host, wifi_cfg.port);
                    pico_canvas_present_gray16(false);
                }
            }
        }

        /* 5. Execute chosen EPD update */
        if (refresh_fast_browse && bstate.compatible) {
            esp_err_t preview_err = pico_bridge_fetch_shelf_mono(&wifi_cfg, "crate", browse_idx, landscape, rx_mono);
            if (preview_err == ESP_OK) {
                if (landscape && landscape_flip_180) {
                    pico_mono_rotate_180(rx_mono, BSP_EPD_MONO_FRAME_BYTES);
                }
                preview_err = pico_canvas_blit_raw_mono(rx_mono, false);
            }
            if (preview_err == ESP_OK) {
                preview_visible_us = esp_timer_get_time();
            } else {
                pending_confirm = false;
                retry_gray16 = true;
                poll_ms = PICO_HEALTH_POLL_PORTRAIT_MS;
            }
        } else if (refresh_gray16 && bstate.compatible) {
            bool full_refresh = force_gc16 || retry_full_refresh || !had_first_frame;
            esp_err_t frame_err = pico_bridge_fetch_current_gray16(&wifi_cfg, landscape, rx_gray16);
            if (frame_err == ESP_OK) {
                frame_err = pico_canvas_blit_raw_gray16(rx_gray16, landscape, full_refresh);
            }
            retry_gray16 = frame_err != ESP_OK;
            retry_full_refresh = retry_gray16 && full_refresh;
            if (frame_err == ESP_OK) {
                last_frame_ver = bstate.frame_ver;
                had_first_frame = true;
            }
        }

        /* 6. Idle EPD HV rail power-off after 8s */
        pico_canvas_tick_idle(esp_timer_get_time() / 1000);

        /* 7. Battery delta sync & heap telemetry */
        batt_ms += dt_ms;
        if (batt_ms >= BATT_REFRESH_MS) {
            batt_ms = 0;
            bool prev_ext = batt.ext_power;
            (void)pico_power_read_battery(hw, &batt);
            pico_power_set_ext_power(batt.ext_power);
            if (batt.ext_power != prev_ext) {
                pico_wifi_set_power_save(batt.ext_power);
                pico_power_policy_mark_activity(&pwr_policy);
            }
            bool batt_changed = batt.ext_power != last_reported_ext_pwr ||
                batt.valid != (last_reported_batt_pct >= 0) ||
                (batt.valid && abs((int)batt.soc_pct - last_reported_batt_pct) >= 2);
            if (bstate.online && bstate.compatible && !pending_confirm && batt_changed) {
                if (pico_bridge_send_cmd(&wifi_cfg, "heartbeat", "crate", bstate.album_index,
                                         posture_name(fsm.stable), batt.valid, batt.soc_pct,
                                         batt.ext_power, &bstate) == ESP_OK) {
                    last_reported_batt_pct = batt.valid ? (int)batt.soc_pct : -1;
                    last_reported_ext_pwr = batt.ext_power;
                }
            }
        }

        heap_ms += dt_ms;
        if (heap_ms >= HEAP_LOG_MS) {
            heap_ms = 0;
            log_heap_telemetry("periodic");
        }

        /* 8. P2: Auto portrait-idle Light-Sleep (preserving album cover, never pausing Mac) */
        bool interaction_active = pending_confirm || pico_input_is_active() || (fsm.cand_ms > 0);
        pico_power_policy_tick(&pwr_policy, dt_ms, interaction_active);
        if (hw && hw->pmu_ready && pico_power_policy_should_auto_sleep(
                &pwr_policy, fsm.stable, batt.ext_power, had_first_frame, interaction_active)) {
            ESP_LOGI(TAG, "Portrait idle timeout reached; entering auto light-sleep (preserving cover, Mac playback NOT paused)");
            pico_bridge_client_deinit();
            pico_wake_reason_t wake = pico_power_enter_light_sleep(hw, true);

            (void)pico_power_read_battery(hw, &batt);
            pico_power_set_ext_power(batt.ext_power);
            if (pico_wifi_connect(&wifi_cfg, batt.ext_power) == ESP_OK) {
                pico_wifi_get_ip(ip_str, sizeof(ip_str));
            }
            offline_misses = 0;
            shown_offline = false;
            shown_incompatible = false;
            poll_ms = PICO_HEALTH_POLL_ACTIVE_MS;
            pico_power_policy_mark_activity(&pwr_policy);
            last_loop_ms = esp_timer_get_time() / 1000;
            if (wake != PICO_WAKE_NONE) {
                ESP_LOGI(TAG, "Auto light-sleep wake (%s); syncing silently",
                         wake == PICO_WAKE_PICKUP ? "pickup" : "power key");
            }
            log_heap_telemetry("auto_wake_wifi");
            continue;
        }

        /* 9. Event-driven sleep wait */
        uint32_t wait_ms = pico_power_policy_loop_wait_ms(&pwr_policy, interaction_active);
        uint32_t notified = 0;
        (void)xTaskNotifyWait(0, UINT32_MAX, &notified, pdMS_TO_TICKS(wait_ms));
    }
}
