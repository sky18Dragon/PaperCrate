/*
 * Shared I2C1 sensor bus for reTerminal Sticky (SDA=1, SCL=0):
 * - LSM6DS3TR-C 6-axis IMU @ 0x6A
 * - BQ27220 fuel gauge @ 0x55
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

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
    bool ext_power;
} sticky_battery_t;

esp_err_t sticky_i2c1_init(void);
esp_err_t sticky_imu_read(sticky_imu_sample_t *out);
esp_err_t sticky_battery_read(sticky_battery_t *out);

#ifdef __cplusplus
}
#endif
