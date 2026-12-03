/*
 * PaperCrate M1 Standalone Firmware:
 * - Power latch + external power + buttons + ordered deep sleep
 * - Shared I2C1 (LSM6DS3TR-C IMU + BQ27220 fuel gauge)
 * - GT911 touch swipe/tap on I2C0
 * - Pure-C posture FSM (Landscape=Play, Portrait=Pause, Flat=Hold, Tilt=Browse)
 * - Hybrid EPD refresh: 1-bit fast while browsing -> 4-level grayscale after 2s dwell
 */
#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "posture_fsm.h"
#include "sticky_i2c1.h"
#include "sticky_power.h"
#include "sticky_touch.h"
#include "ui/epd_canvas.h"

static const char *TAG = "papercrate_m1";

#define LOOP_PERIOD_MS      50U
#define DWELL_CONFIRM_MS    2000U
#define BATT_REFRESH_MS     10000U

typedef struct {
    const char *album;
    const char *title;
    const char *artist;
    uint8_t variant;
} mock_album_t;

static const mock_album_t s_crate_albums[] = {
    {"JAY (2000)", "ADORABLE LADY", "JAY CHOU", 0},
    {"IN RAINBOWS", "WEIRD FISHES", "RADIOHEAD", 1},
    {"KIND OF BLUE", "SO WHAT", "MILES DAVIS", 2},
    {"RANDOM ACCESS", "INSTANT CRUSH", "DAFT PUNK", 3},
};

static const mock_album_t s_recent_albums[] = {
    {"TO GRANDMA", "DANJIA SONG", "TOY CAPTAIN", 2},
    {"DISCOVERY", "DIGITAL LOVE", "DAFT PUNK", 1},
    {"FANTASY", "SIMPLE LOVE", "JAY CHOU", 0},
};

void app_main(void)
{
    ESP_ERROR_CHECK(sticky_power_init());
    ESP_ERROR_CHECK(sticky_i2c1_init());
    esp_err_t touch_err = sticky_touch_init();
    if (touch_err != ESP_OK) {
        ESP_LOGW(TAG, "Touch init warning: %s", esp_err_to_name(touch_err));
    }
    ESP_ERROR_CHECK(epd_canvas_init());

    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    sticky_battery_t batt = {0};
    sticky_battery_read(&batt);

    /* Sample initial IMU briefly so initial orientation matches physical placement. */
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
    bool playing = (fsm.stable == POSTURE_LANDSCAPE);
    int shelf_kind = 0; /* 0 = PRIVATE CRATE, 1 = RECENT */
    int album_idx = 0;
    bool pending_confirm = false;
    uint32_t dwell_ms = 0;
    uint32_t batt_ms = 0;

    ESP_LOGI(TAG, "M1 ready: initial posture=%s ext_pwr=%d batt=%u%% (%umV)",
             posture_name(fsm.stable), batt.ext_power, batt.soc_pct, batt.voltage_mv);

    const mock_album_t *list = (shelf_kind == 0) ? s_crate_albums : s_recent_albums;
    int count = (shelf_kind == 0) ? 4 : 3;
    epd_card_model_t model = {
        .shelf_label = (shelf_kind == 0) ? "PRIVATE CRATE" : "RECENT",
        .album_name = list[album_idx].album,
        .track_title = list[album_idx].title,
        .artist = list[album_idx].artist,
        .album_index = album_idx,
        .album_count = count,
        .landscape = landscape,
        .playing = playing,
        .pending_confirm = false,
        .battery_pct = batt.soc_pct,
        .battery_valid = batt.gauge_valid,
        .ext_power = batt.ext_power,
        .art_variant = list[album_idx].variant,
    };
    epd_canvas_render_card(&model);
    ESP_ERROR_CHECK(epd_canvas_present_gray4());

    for (;;) {
        bool need_fast = false;
        bool need_gray4 = false;

        if (sticky_imu_read(&imu) == ESP_OK && imu.valid) {
            posture_event_t pe = posture_fsm_update(&fsm, LOOP_PERIOD_MS,
                                                    imu.ax_g, imu.ay_g, imu.az_g,
                                                    imu.gx_dps, imu.gy_dps, imu.gz_dps);
            if (pe == POSTURE_EVT_LANDSCAPE) {
                landscape = true;
                playing = true;
                need_gray4 = true;
                ESP_LOGI(TAG, "POSTURE -> LANDSCAPE (PLAY)");
            } else if (pe == POSTURE_EVT_PORTRAIT) {
                landscape = false;
                playing = false;
                pending_confirm = false;
                need_gray4 = true;
                ESP_LOGI(TAG, "POSTURE -> PORTRAIT (PAUSE)");
            } else if (pe == POSTURE_EVT_TILT_NEXT || pe == POSTURE_EVT_TILT_PREV) {
                count = (shelf_kind == 0) ? 4 : 3;
                album_idx = (pe == POSTURE_EVT_TILT_NEXT)
                    ? (album_idx + 1) % count
                    : (album_idx - 1 + count) % count;
                pending_confirm = true;
                dwell_ms = 0;
                need_fast = true;
                ESP_LOGI(TAG, "TILT -> album %d/%d", album_idx + 1, count);
            }
        }

        sticky_touch_event_t te = sticky_touch_poll(landscape);
        if (te == TOUCH_EVT_SWIPE_LEFT || te == TOUCH_EVT_SWIPE_RIGHT) {
            count = (shelf_kind == 0) ? 4 : 3;
            album_idx = (te == TOUCH_EVT_SWIPE_LEFT)
                ? (album_idx + 1) % count
                : (album_idx - 1 + count) % count;
            pending_confirm = true;
            dwell_ms = 0;
            need_fast = true;
            ESP_LOGI(TAG, "SWIPE -> album %d/%d", album_idx + 1, count);
        } else if (te == TOUCH_EVT_TAP && pending_confirm) {
            pending_confirm = false;
            playing = landscape;
            need_gray4 = true;
            ESP_LOGI(TAG, "TAP -> confirm album %d", album_idx + 1);
        }

        sticky_key_event_t ke = sticky_keys_poll(LOOP_PERIOD_MS);
        if (ke == KEY_EVT_UP_SHORT || ke == KEY_EVT_DOWN_SHORT) {
            shelf_kind = 1 - shelf_kind;
            album_idx = 0;
            pending_confirm = true;
            dwell_ms = 0;
            need_fast = true;
            ESP_LOGI(TAG, "KEY -> switch shelf %s", shelf_kind == 0 ? "CRATE" : "RECENT");
        } else if (ke == KEY_EVT_AI_SHORT) {
            pending_confirm = false;
            need_gray4 = true;
            ESP_LOGI(TAG, "KEY AI -> force gray4 refresh");
        } else if (ke == KEY_EVT_AI_LONG_2S) {
            ESP_LOGI(TAG, "KEY AI 2s -> entering deep sleep");
            epd_canvas_render_sleep(landscape);
            epd_canvas_present_fast();
            sticky_enter_deep_sleep();
        }

        if (pending_confirm) {
            dwell_ms += LOOP_PERIOD_MS;
            if (dwell_ms >= DWELL_CONFIRM_MS) {
                pending_confirm = false;
                playing = landscape;
                need_gray4 = true;
                ESP_LOGI(TAG, "DWELL 2s -> auto-play album %d", album_idx + 1);
            }
        }

        batt_ms += LOOP_PERIOD_MS;
        if (batt_ms >= BATT_REFRESH_MS) {
            batt_ms = 0;
            sticky_battery_read(&batt);
        }

        if (need_fast || need_gray4) {
            list = (shelf_kind == 0) ? s_crate_albums : s_recent_albums;
            count = (shelf_kind == 0) ? 4 : 3;
            model.shelf_label = (shelf_kind == 0) ? "PRIVATE CRATE" : "RECENT";
            model.album_name = list[album_idx].album;
            model.track_title = list[album_idx].title;
            model.artist = list[album_idx].artist;
            model.album_index = album_idx;
            model.album_count = count;
            model.landscape = landscape;
            model.playing = playing;
            model.pending_confirm = pending_confirm;
            model.battery_pct = batt.soc_pct;
            model.battery_valid = batt.gauge_valid;
            model.ext_power = batt.ext_power;
            model.art_variant = list[album_idx].variant;

            epd_canvas_render_card(&model);
            if (need_gray4) {
                epd_canvas_present_gray4();
            } else {
                epd_canvas_present_fast();
            }
        }

        vTaskDelay(pdMS_TO_TICKS(LOOP_PERIOD_MS));
    }
}
