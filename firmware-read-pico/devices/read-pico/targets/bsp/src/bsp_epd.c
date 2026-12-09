/*
 * Copyright (c) 2026 CodeCraft AI Hardware contributors.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "bsp_epd.h"
#include "bsp_epd_policy.h"

#include <string.h>

#include "e0470_epaper_waveform.h"
#include "epd_highlevel.h"
#include "epdiy.h"
#include "esp_log.h"
#if CONFIG_PM_ENABLE
#include "esp_pm.h"
#endif
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "read_pico_board.h"
#include "read_pico_epd_timing.h"
#include "read_pico_pmu.h"
#include "sy7636a.h"

static const char *TAG = "bsp_epd";

#define PICO_PREFILL_FULL_NORMAL   48
#define PICO_PREFILL_FULL_RECOVERY 64
#define PICO_TEMP_RESAMPLE_MS      10000LL

static SemaphoreHandle_t s_lock;
static read_pico_handle_t s_hw;
static bool s_ready;
static bool s_vcom_loaded;
static int s_vcom_mv;
static bsp_epd_refresh_policy_t s_refresh_policy;
static int s_panel_temp_c = E0470_DEFAULT_TEMP_C;
static int64_t s_last_temp_sample_ms;
static bool s_pclk_degraded;
static bool s_has_valid_back_fb;
#if CONFIG_PM_ENABLE
static esp_pm_lock_handle_t s_pm_cpu_lock;
static esp_pm_lock_handle_t s_pm_ls_lock;
#endif

static void epd_pm_lock_init(void)
{
#if CONFIG_PM_ENABLE
    if (!s_pm_cpu_lock) {
        (void)esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "epd_cpu", &s_pm_cpu_lock);
    }
    if (!s_pm_ls_lock) {
        (void)esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "epd_ls", &s_pm_ls_lock);
    }
#endif
}

static void epd_pm_acquire(void)
{
#if CONFIG_PM_ENABLE
    if (s_pm_cpu_lock) {
        (void)esp_pm_lock_acquire(s_pm_cpu_lock);
    }
    if (s_pm_ls_lock) {
        (void)esp_pm_lock_acquire(s_pm_ls_lock);
    }
#endif
}

static void epd_pm_release(void)
{
#if CONFIG_PM_ENABLE
    if (s_pm_ls_lock) {
        (void)esp_pm_lock_release(s_pm_ls_lock);
    }
    if (s_pm_cpu_lock) {
        (void)esp_pm_lock_release(s_pm_cpu_lock);
    }
#endif
}

static const uint8_t k_mono_pair_to_gray4[4] = {
    0x00, /* 00: even=black, odd=black */
    0xF0, /* 01: even=black, odd=white */
    0x0F, /* 10: even=white, odd=black */
    0xFF, /* 11: even=white, odd=white */
};

static esp_err_t lock_epd(void)
{
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(30000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    epd_pm_acquire();
    return ESP_OK;
}

static void unlock_epd(void)
{
    epd_pm_release();
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

static int active_prefill_lines(void)
{
    return s_pclk_degraded ? PICO_PREFILL_FULL_RECOVERY : PICO_PREFILL_FULL_NORMAL;
}

static void sync_panel_temperature(bool force_read)
{
    int64_t now_ms = esp_timer_get_time() / 1000;
    if (!force_read && (now_ms - s_last_temp_sample_ms) < PICO_TEMP_RESAMPLE_MS) {
        return;
    }

    int raw_c = E0470_DEFAULT_TEMP_C;
    bool got_temp = false;
    if (force_read) {
        const sy7636a_status_t *st = sy7636a_last(read_pico_sy7636a());
        if (st && st->on) {
            raw_c = (int)st->temperature_c;
            got_temp = true;
        }
    }
    if (!got_temp) {
        raw_c = (int)epd_ambient_temperature();
    }

    int panel_c = e0470_compensate_panel_temp(raw_c);
    s_panel_temp_c = panel_c;
    s_last_temp_sample_ms = now_ms;

    e0470_temp_zone_info_t info;
    if (e0470_waveform_select_temp(panel_c, &info)) {
        epd_leading_skip_invalidate();
        ESP_LOGI(TAG,
                 "LUT temp zone -> %d [%d,%d)C (raw=%dC panel=%dC): DU=%dph GC16=%dph GL16=%dph tick=%d epdw=%d",
                 info.zone_index, info.temp_min_c, info.temp_max_c,
                 raw_c, panel_c, info.du_phases, info.gc16_phases,
                 info.gl16_phases, info.gl16_white_tick_phase, info.using_epdw);
    }
}

static esp_err_t recover_if_underrun(enum EpdDrawError err)
{
    if (err == EPD_DRAW_SUCCESS) {
        return ESP_OK;
    }
    if (err & EPD_DRAW_EMPTY_LINE_QUEUE) {
        ESP_LOGW(TAG, "Line queue underrun (err=0x%x); falling back to %d MHz",
                 (unsigned)err, READ_PICO_EPD_PCLK_MIN_MHZ);
        s_pclk_degraded = true;
        read_pico_epd_set_pclk(READ_PICO_EPD_PCLK_MIN_MHZ);
        read_pico_epd_use_scan(READ_PICO_EPD_SCAN_FULL);
        epd_lcd_set_prefill_lines(PICO_PREFILL_FULL_RECOVERY);
        epd_poweron();
        sync_panel_temperature(true);
        epd_clear();
        enum EpdDrawError rerr = epd_hl_update_screen_from_white(&s_hw.hl, MODE_GC16, s_panel_temp_c);
        if (rerr == EPD_DRAW_SUCCESS) {
            bsp_epd_refresh_policy_on_gray16(&s_refresh_policy, true);
            s_has_valid_back_fb = true;
            return ESP_OK;
        }
        ESP_LOGE(TAG, "Underrun recovery failed (err=0x%x)", (unsigned)rerr);
        epd_poweroff();
        s_has_valid_back_fb = false;
        return ESP_FAIL;
    }
    ESP_LOGW(TAG, "epdiy update returned err=0x%x", (unsigned)err);
    epd_poweroff();
    s_has_valid_back_fb = false;
    return ESP_FAIL;
}

esp_err_t bsp_epd_init(void)
{
    if (s_ready) return ESP_OK;
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) return ESP_ERR_NO_MEM;
    }
    epd_pm_lock_init();
    epd_pm_acquire();

    esp_err_t err = read_pico_init(&s_hw);
    if (err != ESP_OK) {
        epd_pm_release();
        ESP_LOGE(TAG, "read_pico_init failed: %s", esp_err_to_name(err));
        return err;
    }

    /* Official lifecycle: read factory-calibrated VCOM from CW32L010 PMU after read_pico_init(). */
    s_vcom_loaded = false;
    s_vcom_mv = 0;
    if (s_hw.pmu_ready) {
        int mv = 0;
        for (int i = 0; i < 3; i++) {
            if (read_pico_pmu_vcom_get(&mv) == ESP_OK) {
                epd_set_vcom((uint16_t)mv);
                s_vcom_loaded = true;
                s_vcom_mv = mv;
                ESP_LOGI(TAG, "Factory VCOM loaded from PMU: %d mV", mv);
                break;
            }
        }
        if (!s_vcom_loaded) {
            ESP_LOGW(TAG, "PMU factory VCOM unset or unreadable; keeping board default");
        }
        if (read_pico_pmu_refresh() == ESP_OK) {
            const pmu_snapshot_t *pmu = read_pico_pmu_get();
            if (pmu) {
                ESP_LOGI(TAG, "PMU fw=%u.%u.%u hw_rev=%u batt=%umV soc=%u%%o charge=%s",
                         pmu->fw_major, pmu->fw_minor, pmu->fw_patch,
                         pmu->hw_rev, pmu->battery_mv, pmu->soc_permille,
                         pmu_charge_name(pmu->charge_state));
            }
        }
    } else {
        ESP_LOGW(TAG, "PMU not ready; VCOM remains board default");
    }

    ESP_LOGI(TAG, "Peripherals: sensor_ready=%d (whoami=0x%02x ver=0x%02x) touch_ready=%d pmu_ready=%d",
             s_hw.sensor_ready, s_hw.sensor_whoami, s_hw.sensor_version,
             s_hw.touch_ready, s_hw.pmu_ready);

    bsp_epd_refresh_policy_init(&s_refresh_policy);
    s_pclk_degraded = false;
    s_has_valid_back_fb = false;
    s_last_temp_sample_ms = 0;

    epd_poweron();
    read_pico_i2c_census_take();
    sync_panel_temperature(true);
    {
        e0470_temp_zone_info_t zinfo;
        e0470_waveform_get_zone_info(&zinfo);
        ESP_LOGI(TAG,
                 "LUT active: zone=%d [%d,%d)C panel=%dC DU=%dph GC16=%dph GL16=%dph tick=%d epdw=%d",
                 zinfo.zone_index, zinfo.temp_min_c, zinfo.temp_max_c, s_panel_temp_c,
                 zinfo.du_phases, zinfo.gc16_phases, zinfo.gl16_phases,
                 zinfo.gl16_white_tick_phase, zinfo.using_epdw);
    }
    epd_clear();
    epd_hl_set_all_white(&s_hw.hl);
    s_has_valid_back_fb = true;
    epd_poweroff();
    epd_pm_release();

    s_ready = true;
    return ESP_OK;
}

esp_err_t bsp_epd_update_gray16(const uint8_t *frame_415872, bool full_gc16)
{
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    if (!frame_415872) return ESP_ERR_INVALID_ARG;

    esp_err_t lerr = lock_epd();
    if (lerr != ESP_OK) return lerr;

    if (!full_gc16 && s_has_valid_back_fb &&
        memcmp(s_hw.hl.back_fb, frame_415872, BSP_EPD_GRAY16_FRAME_BYTES) == 0) {
        ESP_LOGD(TAG, "Skipping identical gray16 frame");
        unlock_epd();
        return ESP_OK;
    }

    bool use_gc16 = bsp_epd_refresh_policy_should_use_gc16(&s_refresh_policy, full_gc16);
    bool was_off = !read_pico_rails_on();

    memcpy(s_hw.framebuffer, frame_415872, BSP_EPD_GRAY16_FRAME_BYTES);
    read_pico_epd_use_scan(READ_PICO_EPD_SCAN_FULL);
    epd_lcd_set_prefill_lines(active_prefill_lines());
    epd_poweron();
    sync_panel_temperature(was_off);
    enum EpdDrawMode mode = use_gc16 ? MODE_GC16 : MODE_GL16;
    enum EpdDrawError derr = epd_hl_update_screen_full(&s_hw.hl, mode, s_panel_temp_c);
    esp_err_t res = ESP_OK;
    if (derr == EPD_DRAW_SUCCESS) {
        bsp_epd_refresh_policy_on_gray16(&s_refresh_policy, use_gc16);
        s_has_valid_back_fb = true;
        int diff_ms = 0, draw_ms = 0, copy_ms = 0;
        epd_hl_last_timing(&diff_ms, &draw_ms, &copy_ms);
        ESP_LOGI(TAG, "gray16 %s temp=%dC skip=%d diff=%dms draw=%dms copy=%dms",
                 use_gc16 ? "GC16" : "GL16", s_panel_temp_c, epd_last_leading_skip(),
                 diff_ms, draw_ms, copy_ms);
    } else {
        res = recover_if_underrun(derr);
    }

    unlock_epd();
    return res;
}

esp_err_t bsp_epd_update_mono(const uint8_t *frame_103968, bool full_refresh)
{
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    if (!frame_103968) return ESP_ERR_INVALID_ARG;

    esp_err_t lerr = lock_epd();
    if (lerr != ESP_OK) return lerr;

    uint8_t *dst = s_hw.framebuffer;
    for (size_t i = 0; i < BSP_EPD_MONO_FRAME_BYTES; i++) {
        uint8_t b = frame_103968[i];
        dst[i * 4 + 0] = k_mono_pair_to_gray4[(b >> 6) & 0x03];
        dst[i * 4 + 1] = k_mono_pair_to_gray4[(b >> 4) & 0x03];
        dst[i * 4 + 2] = k_mono_pair_to_gray4[(b >> 2) & 0x03];
        dst[i * 4 + 3] = k_mono_pair_to_gray4[b & 0x03];
    }

    if (!full_refresh && s_has_valid_back_fb &&
        memcmp(s_hw.hl.back_fb, s_hw.framebuffer, BSP_EPD_GRAY16_FRAME_BYTES) == 0) {
        ESP_LOGD(TAG, "Skipping identical mono frame");
        unlock_epd();
        return ESP_OK;
    }

    bool was_off = !read_pico_rails_on();
    read_pico_epd_use_scan(READ_PICO_EPD_SCAN_FULL);
    epd_lcd_set_prefill_lines(active_prefill_lines());
    epd_poweron();
    sync_panel_temperature(was_off);
    enum EpdDrawError derr = full_refresh
        ? epd_hl_update_screen_full(&s_hw.hl, MODE_GC16, s_panel_temp_c)
        : epd_hl_update_screen(&s_hw.hl, MODE_DU, s_panel_temp_c);
    esp_err_t res = ESP_OK;
    if (derr == EPD_DRAW_SUCCESS) {
        bsp_epd_refresh_policy_on_mono(&s_refresh_policy, full_refresh);
        s_has_valid_back_fb = true;
        int diff_ms = 0, draw_ms = 0, copy_ms = 0;
        epd_hl_last_timing(&diff_ms, &draw_ms, &copy_ms);
        ESP_LOGI(TAG, "mono %s temp=%dC skip=%d diff=%dms draw=%dms copy=%dms",
                 full_refresh ? "GC16" : "DU", s_panel_temp_c, epd_last_leading_skip(),
                 diff_ms, draw_ms, copy_ms);
    } else {
        res = recover_if_underrun(derr);
    }

    unlock_epd();
    return res;
}

esp_err_t bsp_epd_clear_white(void)
{
    if (!s_ready) return ESP_ERR_INVALID_STATE;

    esp_err_t lerr = lock_epd();
    if (lerr != ESP_OK) return lerr;

    bool was_off = !read_pico_rails_on();
    epd_hl_set_all_white(&s_hw.hl);
    read_pico_epd_use_scan(READ_PICO_EPD_SCAN_FULL);
    epd_lcd_set_prefill_lines(active_prefill_lines());
    epd_poweron();
    sync_panel_temperature(was_off);
    enum EpdDrawError derr = epd_hl_update_screen_full(&s_hw.hl, MODE_GC16, s_panel_temp_c);
    esp_err_t res = ESP_OK;
    if (derr == EPD_DRAW_SUCCESS) {
        bsp_epd_refresh_policy_on_gray16(&s_refresh_policy, true);
        s_has_valid_back_fb = true;
    } else {
        res = recover_if_underrun(derr);
    }

    unlock_epd();
    return res;
}

void bsp_epd_poweroff_rails(void)
{
    if (!s_ready) return;
    if (lock_epd() == ESP_OK) {
        epd_poweroff();
        unlock_epd();
    }
}

bool bsp_epd_vcom_loaded(int *out_mv)
{
    if (out_mv) *out_mv = s_vcom_mv;
    return s_vcom_loaded;
}

read_pico_handle_t *bsp_epd_hw(void)
{
    return s_ready ? &s_hw : NULL;
}
