/*
 * Copyright (c) 2026 CodeCraft AI Hardware contributors.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "bsp_epd.h"

#include <string.h>

#include "e0470_epaper_waveform.h"
#include "epd_highlevel.h"
#include "epdiy.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "read_pico_board.h"
#include "read_pico_epd_timing.h"
#include "read_pico_pmu.h"

static const char *TAG = "bsp_epd";

#define PICO_AMBIENT_TEMP_C 25

static SemaphoreHandle_t s_lock;
static read_pico_handle_t s_hw;
static bool s_ready;
static bool s_vcom_loaded;
static int s_vcom_mv;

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
    return ESP_OK;
}

static void unlock_epd(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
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
        read_pico_epd_set_pclk(READ_PICO_EPD_PCLK_MIN_MHZ);
        read_pico_epd_use_scan(READ_PICO_EPD_SCAN_FULL);
        epd_lcd_set_prefill_lines(32);
        epd_poweron();
        epd_clear();
        epd_hl_update_screen_from_white(&s_hw.hl, MODE_GC16, PICO_AMBIENT_TEMP_C);
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGW(TAG, "epdiy update returned err=0x%x", (unsigned)err);
    return ESP_FAIL;
}

esp_err_t bsp_epd_init(void)
{
    if (s_ready) return ESP_OK;
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) return ESP_ERR_NO_MEM;
    }

    esp_err_t err = read_pico_init(&s_hw);
    if (err != ESP_OK) {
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

    epd_poweron();
    read_pico_i2c_census_take();
    epd_clear();
    epd_hl_set_all_white(&s_hw.hl);
    epd_poweroff();

    s_ready = true;
    return ESP_OK;
}

esp_err_t bsp_epd_update_gray16(const uint8_t *frame_415872, bool full_gc16)
{
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    if (!frame_415872) return ESP_ERR_INVALID_ARG;

    esp_err_t lerr = lock_epd();
    if (lerr != ESP_OK) return lerr;

    memcpy(s_hw.framebuffer, frame_415872, BSP_EPD_GRAY16_FRAME_BYTES);
    read_pico_epd_use_scan(READ_PICO_EPD_SCAN_FULL);
    epd_lcd_set_prefill_lines(32);
    epd_poweron();
    enum EpdDrawMode mode = full_gc16 ? MODE_GC16 : MODE_GL16;
    enum EpdDrawError derr = epd_hl_update_screen_full(&s_hw.hl, mode, PICO_AMBIENT_TEMP_C);
    esp_err_t res = recover_if_underrun(derr);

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

    read_pico_epd_use_scan(READ_PICO_EPD_SCAN_FULL);
    epd_lcd_set_prefill_lines(32);
    epd_poweron();
    enum EpdDrawError derr = full_refresh
        ? epd_hl_update_screen_full(&s_hw.hl, MODE_GC16, PICO_AMBIENT_TEMP_C)
        : epd_hl_update_screen(&s_hw.hl, MODE_DU, PICO_AMBIENT_TEMP_C);
    esp_err_t res = recover_if_underrun(derr);

    unlock_epd();
    return res;
}

esp_err_t bsp_epd_clear_white(void)
{
    if (!s_ready) return ESP_ERR_INVALID_STATE;

    esp_err_t lerr = lock_epd();
    if (lerr != ESP_OK) return lerr;

    epd_hl_set_all_white(&s_hw.hl);
    read_pico_epd_use_scan(READ_PICO_EPD_SCAN_FULL);
    epd_lcd_set_prefill_lines(32);
    epd_poweron();
    enum EpdDrawError derr = epd_hl_update_screen_full(&s_hw.hl, MODE_GC16, PICO_AMBIENT_TEMP_C);
    esp_err_t res = recover_if_underrun(derr);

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
