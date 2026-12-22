/*
 * PaperCrate Firmware for reTerminal Sticky (P0 + P1 + P2 Power Optimized):
 * - ESP-IDF PM (240/40 MHz DFS + Tickless Idle Auto Light-Sleep)
 * - SSD1677 idle Deep Sleep + EPD_EN power gating + PM-locked SPI transfers
 * - LSM6DS3TR-C on-demand gyro (LP 26 Hz accel resting) + Wake-on-Motion IRQ
 * - GT911 GPIO21 interrupt-driven touch + clean sleep/power-down
 * - Wi-Fi MAX_MODEM (listen_interval=5) + HTTP Keep-Alive + adaptive polling
 * - Landscape Cover Flow record shelf (pause + browse), portrait now-playing player (play):
 *   tap prev / play-pause / next or an "Up Next" row, swipe to change track
 * - Landscape-shelf battery-idle auto Deep Sleep preserving the displayed shelf
 */
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bsp_epd.h"
#include "bsp_pins.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net/bridge_client.h"
#include "net/sticky_wifi.h"
#include "epd_refresh_policy.h"
#include "now_playing_hit.h"
#include "posture_fsm.h"
#include "power_policy.h"
#include "sticky_i2c1.h"
#include "sticky_power.h"
#include "sticky_touch.h"
#include "ui/epd_canvas.h"

static const char *TAG = "papercrate";

#define BOOT_SETTLE_STEP_MS  50U
#define DWELL_CONFIRM_MS     2000U
#define BATT_REFRESH_MS      15000U

#define NOTIFY_BIT_KEY       (1U << 0)
#define NOTIFY_BIT_TOUCH     (1U << 1)
#define NOTIFY_BIT_IMU       (1U << 2)

#define STICKY_RTC_MAGIC     0x50435231U

typedef struct {
    uint32_t magic;
    int32_t last_frame_ver;
    int32_t album_index;
    uint8_t last_landscape;
    uint8_t auto_slept;
    uint8_t reserved[2];
    uint32_t checksum;
} sticky_rtc_state_t;

static RTC_NOINIT_ATTR sticky_rtc_state_t s_rtc_state;

static uint32_t compute_rtc_checksum(const sticky_rtc_state_t *st)
{
    uint32_t c = st->magic ^ 0xA55AA55AU;
    c = (c * 131U) ^ (uint32_t)st->last_frame_ver;
    c = (c * 131U) ^ (uint32_t)st->album_index;
    c = (c * 131U) ^ ((uint32_t)st->last_landscape << 8) ^ st->auto_slept;
    return c;
}

/* Cue silently on the landscape shelf; start playback only in the portrait now-playing posture. */
static esp_err_t select_album_for_posture(const sticky_wifi_cfg_t *cfg,
                                          int album_index,
                                          posture_t posture,
                                          const sticky_battery_t *batt,
                                          bridge_state_t *st)
{
    return bridge_client_select_album(cfg, "crate", album_index, posture_name(posture),
                                      posture == POWER_PLAY_POSTURE,
                                      batt->soc_pct, batt->ext_power, st);
}

/* Portrait now-playing tap: transport thirds and "Up Next" rows (zones in core/now_playing_hit.h). */
static esp_err_t handle_now_playing_tap(const sticky_wifi_cfg_t *cfg,
                                        int x,
                                        int y,
                                        posture_t posture,
                                        const sticky_battery_t *batt,
                                        bridge_state_t *st)
{
    np_hit_t hit = now_playing_hit(x, y);
    const char *pn = posture_name(posture);
    const char *cmd = NULL;
    switch (hit.kind) {
    case NP_HIT_PREV:
        cmd = "prev_track";
        break;
    case NP_HIT_NEXT:
        cmd = "next_track";
        break;
    case NP_HIT_PLAY_PAUSE:
        cmd = st->playing ? "pause" : "play";
        break;
    case NP_HIT_UP_NEXT: {
        int track = now_playing_up_next_track(hit.row, st->track_index, st->track_count);
        if (track < 0) return ESP_ERR_NOT_FOUND;
        ESP_LOGI(TAG, "Now-playing Up Next row %d -> track %d", hit.row, track);
        return bridge_client_play_track(cfg, st->album_index, track, pn, batt->soc_pct, batt->ext_power, st);
    }
    default:
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "Now-playing tap -> %s", cmd);
    return bridge_client_send_cmd(cfg, cmd, "crate", st->album_index, pn, batt->soc_pct, batt->ext_power, st);
}

static void enter_setup_portal(bool landscape, const sticky_wifi_cfg_t *existing)
{
    ESP_LOGI(TAG, "Entering SoftAP setup mode (PaperCrate-Setup)");
    bridge_client_deinit();
    epd_canvas_render_setup(landscape);
    epd_canvas_present_gray4();
    sticky_wifi_start_portal(existing);
}

static void enter_ordered_deep_sleep(bool auto_sleep,
                                     bool landscape,
                                     int last_frame_ver,
                                     int album_index,
                                     bool last_frame_landscape)
{
    s_rtc_state.magic = STICKY_RTC_MAGIC;
    s_rtc_state.last_frame_ver = last_frame_ver;
    s_rtc_state.album_index = album_index;
    s_rtc_state.last_landscape = last_frame_landscape ? 1U : 0U;
    s_rtc_state.auto_slept = auto_sleep ? 1U : 0U;
    s_rtc_state.reserved[0] = 0;
    s_rtc_state.reserved[1] = 0;
    s_rtc_state.checksum = compute_rtc_checksum(&s_rtc_state);

    if (!auto_sleep) {
        /* Manual 2s AI-key hold shows explicit sleeping banner. Auto-sleep preserves the album cover. */
        epd_canvas_show_sleep(landscape);
    }

    bridge_client_deinit();
    sticky_wifi_stop();
    sticky_touch_power_down();
    epd_canvas_sleep();

    bool imu_wake = false;
    if (auto_sleep) {
        imu_wake = sticky_imu_prepare_deep_sleep_wom();
    } else {
        sticky_imu_power_down();
    }
    sticky_enter_deep_sleep(imu_wake);
}

void app_main(void)
{
    sticky_rtc_state_t restored = {0};
    bool has_restored_rtc = false;
    uint32_t wake_causes = esp_sleep_get_wakeup_causes();
    if ((wake_causes & (1U << ESP_SLEEP_WAKEUP_EXT1)) != 0 &&
        s_rtc_state.magic == STICKY_RTC_MAGIC &&
        s_rtc_state.checksum == compute_rtc_checksum(&s_rtc_state)) {
        restored = s_rtc_state;
        has_restored_rtc = true;
        uint64_t ext1_status = esp_sleep_get_ext1_wakeup_status();
        ESP_LOGI(TAG, "Wake EXT1 (pins=0x%llx, auto_slept=%u, frame_ver=%ld, album=%ld)",
                 (unsigned long long)ext1_status, restored.auto_slept,
                 (long)restored.last_frame_ver, (long)restored.album_index);
    } else {
        ESP_LOGI(TAG, "Boot wake mask=0x%lx (cold or non-EXT1 reset)", (unsigned long)wake_causes);
    }
    /* Clear RTC retention magic immediately so normal resets never reuse stale state. */
    s_rtc_state.magic = 0;

    ESP_ERROR_CHECK(sticky_power_init());
    ESP_ERROR_CHECK(sticky_wifi_init_nvs());
    ESP_ERROR_CHECK(sticky_i2c1_init());
    bool touch_ok = (sticky_touch_init() == ESP_OK);
    if (!touch_ok) {
        ESP_LOGW(TAG, "GT911 touch init failed; buttons and IMU remain active");
    }
    ESP_ERROR_CHECK(epd_canvas_init());
    ESP_ERROR_CHECK(bridge_cache_init());

#if CONFIG_PM_ENABLE && PAPERCRATE_ENABLE_AUTO_LIGHT_SLEEP
    esp_pm_config_t pm_cfg = {
        .max_freq_mhz = 240,
        .min_freq_mhz = 40,
        .light_sleep_enable = true,
    };
    esp_err_t pm_err = esp_pm_configure(&pm_cfg);
    if (pm_err == ESP_OK) {
        ESP_LOGI(TAG, "PM enabled: max=240MHz min=40MHz auto_light_sleep=1");
    } else {
        ESP_LOGW(TAG, "esp_pm_configure failed: %s", esp_err_to_name(pm_err));
    }
#endif

    esp_err_t isr_err = gpio_install_isr_service(0);
    if (isr_err != ESP_OK && isr_err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "gpio_install_isr_service: %s", esp_err_to_name(isr_err));
    }
    TaskHandle_t main_task = xTaskGetCurrentTaskHandle();
    sticky_power_register_key_notify(main_task, NOTIFY_BIT_KEY);
    if (touch_ok) {
        sticky_touch_register_notify(main_task, NOTIFY_BIT_TOUCH);
    }
    sticky_imu_enable_motion_irq(main_task, NOTIFY_BIT_IMU);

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
    ESP_LOGI(TAG, "Battery: soc=%u%% volt=%umV curr=%dmA avg=%dmA ext_pwr=%d",
             batt.soc_pct, batt.voltage_mv, batt.current_ma, batt.avg_current_ma, (int)batt.ext_power);

    sticky_imu_sample_t imu = {0};
    sticky_imu_set_gyro_active(true);
    for (int i = 0; i < 18; i++) {
        if (sticky_imu_read(&imu) == ESP_OK && imu.valid) {
            posture_fsm_update(&fsm, BOOT_SETTLE_STEP_MS,
                               imu.ax_g, imu.ay_g, imu.az_g,
                               imu.gx_dps, imu.gy_dps, imu.gz_dps);
        }
        vTaskDelay(pdMS_TO_TICKS(BOOT_SETTLE_STEP_MS));
    }

    bool landscape = (fsm.stable != POSTURE_PORTRAIT);

    sticky_wifi_cfg_t wifi_cfg = {0};
    esp_err_t cfg_err = sticky_wifi_load_config(&wifi_cfg);
    if (cfg_err != ESP_OK || sticky_key_up_held_at_boot()) {
        enter_setup_portal(landscape, (cfg_err == ESP_OK) ? &wifi_cfg : NULL);
    }

    bool resumed_cover = (has_restored_rtc && restored.auto_slept == 1U);
    char line1[96];
    char line2[96];
    if (!resumed_cover) {
        snprintf(line1, sizeof(line1), "SSID: %s", wifi_cfg.ssid);
        snprintf(line2, sizeof(line2), "BRIDGE: %s:%u", wifi_cfg.host, wifi_cfg.port);
        epd_canvas_render_status(landscape, "CONNECTING WIFI...", line1, line2);
        epd_canvas_present_fast();
    } else {
        ESP_LOGI(TAG, "Resumed from auto deep sleep; preserving displayed album cover");
    }

    if (sticky_wifi_connect(&wifi_cfg, batt.ext_power) != ESP_OK) {
        if (resumed_cover) {
            /* These credentials worked before sleep: treat it as an outage, not a setup problem. */
            ESP_LOGW(TAG, "Wi-Fi unavailable after auto sleep; reconnecting in background");
        } else {
            ESP_LOGW(TAG, "Wi-Fi connection failed; falling back to SoftAP portal");
            enter_setup_portal(landscape, &wifi_cfg);
        }
    }

    char ip_str[20] = {0};
    sticky_wifi_get_ip(ip_str, sizeof(ip_str));
    ESP_LOGI(TAG, "Connected IP=%s, bridge=%s:%u", ip_str, wifi_cfg.host, wifi_cfg.port);

    power_policy_t policy;
    power_policy_init(&policy);

    epd_refresh_policy_t rpolicy;
    epd_refresh_policy_init(&rpolicy, esp_timer_get_time());

    bridge_state_t bstate = {0};
    int last_frame_ver = resumed_cover ? (int)restored.last_frame_ver : -1;
    if (resumed_cover) {
        bstate.album_index = (int)restored.album_index;
    }
    int offline_misses = 0;
    bool shown_offline = false;
    bool has_album_frame = resumed_cover;
    bool last_frame_landscape = resumed_cover ? (restored.last_landscape != 0U) : landscape;
    bool offline_overlay_dirty = false;
    bool pending_confirm = false;
    bool posture_synced = false; /* false: reconcile playback with the posture after the next health poll */
    int browse_idx = resumed_cover ? (int)restored.album_index : 0;
    int browse_shelf_ver = 0;
    int reported_batt_pct = -1;
    bool reported_ext_pwr = batt.ext_power;
    bool logged_first_batt_tick = false;
    int64_t preview_visible_us = 0;
    uint32_t poll_ms = POWER_POLL_ACTIVE_MS; /* trigger initial sync immediately */
    uint32_t batt_ms = 0;

    int64_t prev_tick_us = esp_timer_get_time();

    for (;;) {
        int64_t now_us = esp_timer_get_time();
        uint32_t dt_ms = (uint32_t)((now_us - prev_tick_us) / 1000LL);
        prev_tick_us = now_us;
        if (dt_ms < 1U) dt_ms = 1U;
        if (dt_ms > 5000U) dt_ms = 5000U;

        power_policy_tick(&policy, dt_ms);

        bool refresh_mono = false;
        bool refresh_gray4 = false;
        bool refresh_fast_browse = false;

        if (pending_confirm && browse_shelf_ver != bstate.shelf_ver) {
            pending_confirm = false;
            refresh_fast_browse = false;
            refresh_mono = true;
        }

        /* 1. Posture, accel motion detect & on-demand gyro */
        if (sticky_imu_read(&imu) == ESP_OK && imu.valid) {
            bool tilt_cand = (fsm.stable == POSTURE_LANDSCAPE && fabsf(imu.ay_g) > 0.17f);
            power_policy_update_motion(&policy, imu.ax_g, imu.ay_g, imu.az_g,
                                       fsm.last_cand != fsm.stable, tilt_cand);
            sticky_imu_set_gyro_active(power_policy_want_gyro(&policy));

            posture_event_t pe = posture_fsm_update(&fsm, dt_ms,
                                                    imu.ax_g, imu.ay_g, imu.az_g,
                                                    imu.gx_dps, imu.gy_dps, imu.gz_dps);
            if (pe == POSTURE_EVT_PORTRAIT) {
                /* Portrait = now playing: confirm a pending shelf preview or resume the cued album. */
                landscape = false;
                bool confirm_preview = pending_confirm;
                int target_idx = confirm_preview ? browse_idx : bstate.album_index;
                pending_confirm = false;
                power_policy_note_activity(&policy, true);
                epd_refresh_policy_note_activity(&rpolicy, now_us);
                ESP_LOGI(TAG, "Posture -> PORTRAIT (play idx=%d)", target_idx);
                esp_err_t err = confirm_preview
                    ? select_album_for_posture(&wifi_cfg, target_idx, POSTURE_PORTRAIT, &batt, &bstate)
                    : bridge_client_send_cmd(&wifi_cfg, "play", "crate", target_idx,
                                             "portrait", batt.soc_pct, batt.ext_power, &bstate);
                posture_synced = (err == ESP_OK);
                refresh_mono = refresh_mono || posture_synced;
            } else if (pe == POSTURE_EVT_LANDSCAPE) {
                /* Landscape = Cover Flow record shelf: pause and browse. */
                landscape = true;
                pending_confirm = false;
                power_policy_note_activity(&policy, true);
                epd_refresh_policy_note_activity(&rpolicy, now_us);
                ESP_LOGI(TAG, "Posture -> LANDSCAPE (pause, record shelf)");
                posture_synced = bridge_client_send_cmd(&wifi_cfg, "pause", "crate", bstate.album_index,
                                                        "landscape", batt.soc_pct, batt.ext_power, &bstate) == ESP_OK;
                refresh_mono = refresh_mono || posture_synced;
            } else if (!shown_offline &&
                       (pe == POSTURE_EVT_TILT_NEXT || pe == POSTURE_EVT_TILT_PREV) &&
                       bstate.album_count > 0) {
                if (!pending_confirm) {
                    browse_idx = bstate.album_index;
                    browse_shelf_ver = bstate.shelf_ver;
                }
                browse_idx = (pe == POSTURE_EVT_TILT_NEXT)
                    ? (browse_idx + 1) % bstate.album_count
                    : (browse_idx < 0 ? bstate.album_count - 1 : (browse_idx - 1 + bstate.album_count) % bstate.album_count);
                pending_confirm = true;
                preview_visible_us = 0;
                refresh_fast_browse = true;
                power_policy_note_activity(&policy, true);
                epd_refresh_policy_note_activity(&rpolicy, now_us);
                ESP_LOGI(TAG, "Tilt %s -> preview idx=%d",
                         (pe == POSTURE_EVT_TILT_NEXT) ? "NEXT" : "PREV", browse_idx);
            }
        }

        /* 2. Touch swipe & tap: drain every gesture queued by the sampler task (including ones made
         *    while the previous iteration blocked), coalescing shelf swipes into a single preview refresh. */
        if (sticky_touch_is_tracking()) {
            power_policy_note_activity(&policy, false);
            epd_refresh_policy_note_activity(&rpolicy, now_us);
        }
        for (sticky_touch_evt_t te = sticky_touch_poll(landscape); te.type != TOUCH_EVT_NONE;
             te = sticky_touch_poll(landscape)) {
            power_policy_note_activity(&policy, false);
            epd_refresh_policy_note_activity(&rpolicy, now_us);
            if (te.type == TOUCH_EVT_SWIPE_LEFT || te.type == TOUCH_EVT_SWIPE_RIGHT) {
                if (!landscape) {
                    pending_confirm = false;
                    const char *track_cmd = (te.type == TOUCH_EVT_SWIPE_LEFT) ? "next_track" : "prev_track";
                    ESP_LOGI(TAG, "Portrait swipe %s -> %s",
                             (te.type == TOUCH_EVT_SWIPE_LEFT) ? "LEFT" : "RIGHT", track_cmd);
                    if (bridge_client_send_cmd(&wifi_cfg, track_cmd, "crate", bstate.album_index,
                                               posture_name(fsm.stable), batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                        refresh_mono = true;
                    }
                } else if (!shown_offline && bstate.album_count > 0) {
                    if (!pending_confirm) {
                        browse_idx = bstate.album_index;
                        browse_shelf_ver = bstate.shelf_ver;
                    }
                    browse_idx = (te.type == TOUCH_EVT_SWIPE_LEFT)
                        ? (browse_idx + 1) % bstate.album_count
                        : (browse_idx < 0 ? bstate.album_count - 1 : (browse_idx - 1 + bstate.album_count) % bstate.album_count);
                    pending_confirm = true;
                    preview_visible_us = 0;
                    refresh_fast_browse = true;
                    ESP_LOGI(TAG, "Shelf swipe %s -> preview album idx=%d",
                             (te.type == TOUCH_EVT_SWIPE_LEFT) ? "LEFT" : "RIGHT", browse_idx);
                }
            } else if (te.type == TOUCH_EVT_TAP) {
                if (pending_confirm && preview_visible_us > 0) {
                    pending_confirm = false;
                    if (select_album_for_posture(&wifi_cfg, browse_idx, fsm.stable, &batt, &bstate) == ESP_OK) {
                        refresh_mono = true;
                    }
                } else if (!landscape && !shown_offline &&
                           handle_now_playing_tap(&wifi_cfg, te.x, te.y, fsm.stable, &batt, &bstate) == ESP_OK) {
                    refresh_mono = true;
                }
            }
        }

        /* 3. Physical buttons */
        sticky_key_event_t ke = sticky_keys_poll();
        if (sticky_keys_any_down() || ke != KEY_EVT_NONE) {
            power_policy_note_activity(&policy, false);
            epd_refresh_policy_note_activity(&rpolicy, now_us);
        }
        if (ke == KEY_EVT_UP_DOWN_HOLD_2S) {
            enter_setup_portal(landscape, &wifi_cfg);
        } else if (ke == KEY_EVT_AI_LONG_2S) {
            ESP_LOGI(TAG, "Manual AI 2s hold -> ordered deep sleep");
            enter_ordered_deep_sleep(false, landscape, last_frame_ver,
                                     bstate.album_index, last_frame_landscape);
        } else if (ke == KEY_EVT_AI_SHORT) {
            pending_confirm = false;
            refresh_gray4 = true;
            poll_ms = POWER_POLL_ACTIVE_MS;
        } else if (!shown_offline &&
                   (ke == KEY_EVT_UP_SHORT || ke == KEY_EVT_DOWN_SHORT) &&
                   bstate.album_count > 0) {
            if (!pending_confirm) {
                browse_idx = bstate.album_index;
                browse_shelf_ver = bstate.shelf_ver;
            }
            browse_idx = (ke == KEY_EVT_DOWN_SHORT)
                ? (browse_idx + 1) % bstate.album_count
                : (browse_idx < 0 ? bstate.album_count - 1 : (browse_idx - 1 + bstate.album_count) % bstate.album_count);
            pending_confirm = true;
            preview_visible_us = 0;
            refresh_fast_browse = true;
            ESP_LOGI(TAG, "Key %s -> preview album idx=%d",
                     (ke == KEY_EVT_DOWN_SHORT) ? "DOWN" : "UP", browse_idx);
        }

        /* 4. 2-second dwell auto-confirm */
        if (pending_confirm && browse_shelf_ver != bstate.shelf_ver) {
            pending_confirm = false;
            refresh_fast_browse = false;
            refresh_mono = true;
        }

        /* Defer the commit while a finger is down so a follow-up swipe is never blocked by select_album. */
        if (pending_confirm && preview_visible_us > 0 && !sticky_touch_is_tracking() &&
            esp_timer_get_time() - preview_visible_us >= DWELL_CONFIRM_MS * 1000LL) {
            pending_confirm = false;
            power_policy_note_activity(&policy, false);
            epd_refresh_policy_note_activity(&rpolicy, esp_timer_get_time());
            if (select_album_for_posture(&wifi_cfg, browse_idx, fsm.stable, &batt, &bstate) == ESP_OK) {
                refresh_mono = true;
            }
        }

        /* 5. Adaptive health sync with Mac bridge */
        poll_ms += dt_ms;
        uint32_t interval = power_policy_health_interval_ms(&policy, fsm.stable, shown_offline, offline_misses);
        if (!pending_confirm && poll_ms >= interval) {
            poll_ms = 0;
            if (bridge_client_poll_health(&wifi_cfg, &bstate) == ESP_OK && bstate.online) {
                offline_misses = 0;
                if (!posture_synced) {
                    if (fsm.stable == POWER_PLAY_POSTURE && !bstate.playing) {
                        ESP_LOGI(TAG, "Portrait sync -> play album %d", bstate.album_index);
                        posture_synced = bridge_client_send_cmd(&wifi_cfg, "play", "crate", bstate.album_index,
                                                                "portrait", batt.soc_pct, batt.ext_power, &bstate) == ESP_OK;
                        refresh_mono = refresh_mono || posture_synced;
                    } else if (fsm.stable == POWER_SHELF_POSTURE && bstate.playing) {
                        ESP_LOGI(TAG, "Landscape shelf sync -> pause");
                        posture_synced = bridge_client_send_cmd(&wifi_cfg, "pause", "crate", bstate.album_index,
                                                                "landscape", batt.soc_pct, batt.ext_power, &bstate) == ESP_OK;
                        refresh_mono = refresh_mono || posture_synced;
                    } else {
                        posture_synced = true;
                        bridge_client_send_cmd(&wifi_cfg, "heartbeat", "crate", bstate.album_index,
                                               posture_name(fsm.stable), batt.soc_pct, batt.ext_power, &bstate);
                    }
                }
                if (shown_offline || offline_overlay_dirty || !has_album_frame ||
                    landscape != last_frame_landscape || bstate.frame_ver != last_frame_ver) {
                    shown_offline = false;
                    refresh_mono = true;
                }
            } else {
                offline_misses++;
                if (offline_misses >= 3 && !shown_offline) {
                    shown_offline = true;
                    if (has_album_frame) {
                        ESP_LOGW(TAG, "Bridge offline; keeping current album frame with OFFLINE status");
                        epd_canvas_overlay_offline(last_frame_landscape);
                        offline_overlay_dirty = true;
                        if (epd_canvas_is_panel_gray4()) {
                            epd_canvas_present_gray4();
                            epd_refresh_policy_record_gray4(&rpolicy, esp_timer_get_time());
                        } else {
                            epd_canvas_present_fast();
                            epd_refresh_policy_record_mono(&rpolicy, false, false, esp_timer_get_time());
                        }
                        power_policy_note_epd_refresh(&policy);
                    } else {
                        sticky_wifi_get_ip(ip_str, sizeof(ip_str));
                        snprintf(line1, sizeof(line1), "STICKY IP: %s", ip_str);
                        snprintf(line2, sizeof(line2), "TARGET: HTTP://%s:%u", wifi_cfg.host, wifi_cfg.port);
                        epd_canvas_render_status(landscape, "WAITING FOR MAC BRIDGE", line1, line2);
                        epd_canvas_present_fast();
                        epd_refresh_policy_record_mono(&rpolicy, false, false, esp_timer_get_time());
                        power_policy_note_epd_refresh(&policy);
                    }
                }
            }
        }

        /* 6. Execute chosen EPD update (Plan A: fast 1-bit diff + periodic clean + 10s gray4 polish) */
        if (refresh_fast_browse) {
            bool clean_full = epd_refresh_policy_should_clean_mono(&rpolicy);
            if (bridge_client_fetch_shelf_mono(&wifi_cfg, "crate", browse_idx, landscape, rx_mono) == ESP_OK &&
                epd_canvas_blit_raw_mono(rx_mono, clean_full) == ESP_OK) {
                int64_t done_us = esp_timer_get_time();
                preview_visible_us = done_us;
                power_policy_note_epd_refresh(&policy);
                epd_refresh_policy_record_mono(&rpolicy, clean_full, true, done_us);
            } else {
                pending_confirm = false;
                last_frame_ver = -1;
                poll_ms = POWER_POLL_SHELF_IDLE_MS;
            }
        } else if (refresh_mono) {
            bool clean_full = epd_refresh_policy_should_clean_mono(&rpolicy);
            if (bridge_client_fetch_current_mono(&wifi_cfg, landscape, rx_mono) == ESP_OK) {
                if (!clean_full && epd_canvas_mono_equals_displayed(rx_mono)) {
                    last_frame_ver = bstate.frame_ver;
                    has_album_frame = true;
                    last_frame_landscape = landscape;
                    offline_overlay_dirty = false;
                    shown_offline = false;
                    offline_misses = 0;
                    rpolicy.gray4_pending = true;
                } else if (epd_canvas_blit_raw_mono(rx_mono, clean_full) == ESP_OK) {
                    last_frame_ver = bstate.frame_ver;
                    has_album_frame = true;
                    last_frame_landscape = landscape;
                    offline_overlay_dirty = false;
                    shown_offline = false;
                    offline_misses = 0;
                    power_policy_note_epd_refresh(&policy);
                    epd_refresh_policy_record_mono(&rpolicy, clean_full, true, esp_timer_get_time());
                }
            }
        } else {
            bool idle_upgrade = !refresh_gray4 && epd_refresh_policy_should_upgrade_gray4(
                &rpolicy,
                true,
                pending_confirm,
                shown_offline,
                has_album_frame,
                sticky_touch_is_tracking(),
                sticky_keys_any_down(),
                esp_timer_get_time());
            if (refresh_gray4 || idle_upgrade) {
                if (idle_upgrade) {
                    ESP_LOGI(TAG, "Idle 10s -> quiet gray4 polish");
                }
                if (bridge_client_fetch_current_gray4(&wifi_cfg, landscape, rx_gray4) == ESP_OK &&
                    epd_canvas_blit_raw_gray4(rx_gray4) == ESP_OK) {
                    last_frame_ver = bstate.frame_ver;
                    has_album_frame = true;
                    last_frame_landscape = landscape;
                    offline_overlay_dirty = false;
                    shown_offline = false;
                    offline_misses = 0;
                    power_policy_note_epd_refresh(&policy);
                    epd_refresh_policy_record_gray4(&rpolicy, esp_timer_get_time());
                } else if (idle_upgrade) {
                    /* Bridge unreachable: wait another idle window before retrying
                     * instead of re-fetching on every loop until offline is detected. */
                    epd_refresh_policy_note_activity(&rpolicy, esp_timer_get_time());
                }
            }
        }

        if (power_policy_should_sleep_epd(&policy, pending_confirm)) {
            if (epd_canvas_sleep() == ESP_OK) {
                power_policy_note_epd_slept(&policy);
            }
        }

        /* 7. Battery, charging telemetry sync & Wi-Fi power-save check */
        batt_ms += dt_ms;
        if (batt_ms >= BATT_REFRESH_MS) {
            batt_ms = 0;
            bool prev_ext = batt.ext_power;
            uint8_t prev_soc = batt.soc_pct;
            sticky_battery_read(&batt);
            if (!logged_first_batt_tick || batt.soc_pct != prev_soc || batt.ext_power != prev_ext) {
                logged_first_batt_tick = true;
                ESP_LOGI(TAG, "Battery: soc=%u%% volt=%umV curr=%dmA avg=%dmA ext_pwr=%d",
                         batt.soc_pct, batt.voltage_mv, batt.current_ma, batt.avg_current_ma, (int)batt.ext_power);
            }
            if (batt.ext_power != prev_ext) {
                sticky_wifi_set_power_save(batt.ext_power);
            }
            if (batt.gauge_valid && !shown_offline && !pending_confirm) {
                /* Report only icon-level / charger changes; the bridge bumps frame_ver and the
                 * regular health poll redraws, so no forced refresh of an unchanged frame here. */
                if (power_policy_should_report_battery(reported_batt_pct, reported_ext_pwr,
                                                       batt.soc_pct, batt.ext_power)) {
                    if (bridge_client_send_cmd(&wifi_cfg, "heartbeat", "crate", bstate.album_index,
                                               posture_name(fsm.stable), batt.soc_pct, batt.ext_power, &bstate) == ESP_OK) {
                        reported_batt_pct = (int)batt.soc_pct;
                        reported_ext_pwr = batt.ext_power;
                    }
                }
            }
        }

        /* 8. Landscape-shelf battery-idle auto Deep Sleep (P2) */
        if (power_policy_should_auto_deep_sleep(&policy,
                                                fsm.stable,
                                                batt.ext_power,
                                                pending_confirm,
                                                sticky_touch_is_tracking(),
                                                sticky_keys_any_down())) {
            ESP_LOGI(TAG, "Shelf battery idle timeout (%u ms) -> auto deep sleep with IMU WoM",
                     (unsigned)policy.idle_ms);
            enter_ordered_deep_sleep(true, landscape, last_frame_ver,
                                     bstate.album_index, last_frame_landscape);
        }

        /* 9. Event-driven wait allowing Tickless Idle auto Light-Sleep between events */
        uint32_t wait_ms = power_policy_loop_wait_ms(&policy,
                                                     pending_confirm,
                                                     sticky_touch_is_tracking(),
                                                     sticky_keys_any_down(),
                                                     fsm.stable);
        uint32_t notified = 0;
        xTaskNotifyWait(0, ULONG_MAX, &notified, pdMS_TO_TICKS(wait_ms));
    }
}
