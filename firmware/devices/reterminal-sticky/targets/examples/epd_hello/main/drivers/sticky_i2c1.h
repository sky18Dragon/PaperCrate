/*
 * Shared I2C1 sensor bus for reTerminal Sticky (SDA=1, SCL=0):
 * - LSM6DS3TR-C 6-axis IMU @ 0x6A (on-demand gyro + Wake-on-Motion INT on GPIO7)
 * - BQ27220 fuel gauge @ 0x55
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

/* IMU interrupt pin from devices/reterminal-sticky/AGENTS.md (not in bsp_pins.h). */
#define STICKY_PIN_IMU_INT 7

typedef struct {
    bool valid;
    float ax_g;
    float ay_g;
    float az_g;
    float gx_dps;
    float gy_dps;
    float gz_dps;
} sticky_imu_sample_t;

typedef struct {
    bool gauge_valid;
    uint8_t soc_pct;
    uint16_t voltage_mv;
    int16_t current_ma;
    int16_t avg_current_ma;
    bool ext_power;
} sticky_battery_t;

esp_err_t sticky_i2c1_init(void);
esp_err_t sticky_imu_read(sticky_imu_sample_t *out);
esp_err_t sticky_imu_set_gyro_active(bool active);
bool sticky_imu_is_gyro_active(void);

/* Enable LSM6DS3TR-C Wake-on-Motion interrupt on GPIO7 (active-LOW) for Light-Sleep/run wake. */
esp_err_t sticky_imu_enable_motion_irq(TaskHandle_t notify_task, uint32_t notify_bit);

/* Configure ultra-low-power 12.5 Hz accel WoM before Deep Sleep. Returns true if GPIO7 is HIGH
 * and safe to arm in EXT1 ANY_LOW mask; returns false if INT line remained asserted LOW. */
bool sticky_imu_prepare_deep_sleep_wom(void);

/* Disable IMU interrupts and power down accel + gyro (for manual Deep Sleep). */
void sticky_imu_power_down(void);

esp_err_t sticky_battery_read(sticky_battery_t *out);

#ifdef __cplusplus
}
#endif
