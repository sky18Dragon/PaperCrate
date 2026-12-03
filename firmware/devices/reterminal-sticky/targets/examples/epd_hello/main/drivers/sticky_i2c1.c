#include "sticky_i2c1.h"

#include "bsp_pins.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sticky_power.h"

static const char *TAG = "sticky_i2c1";

#define I2C_ADDR_BQ27220    0x55
#define I2C_ADDR_LSM6DS3    0x6A

#define LSM6DS3_REG_WHOAMI  0x0F
#define LSM6DS3_REG_CTRL1   0x10
#define LSM6DS3_REG_CTRL2   0x11
#define LSM6DS3_REG_OUTX_L_G 0x22
#define LSM6DS3_REG_OUTX_L_XL 0x28

#define BQ27220_REG_VOLT    0x08
#define BQ27220_REG_SOC     0x2C

static i2c_master_bus_handle_t s_bus1;
static i2c_master_dev_handle_t s_imu;
static i2c_master_dev_handle_t s_bq;

static esp_err_t reg_read(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *out, size_t len)
{
    return i2c_master_transmit_receive(dev, &reg, 1, out, len, 100);
}

static esp_err_t reg_write_u8(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(dev, buf, sizeof(buf), 100);
}

esp_err_t sticky_i2c1_init(void)
{
    if (!s_bus1) {
        const i2c_master_bus_config_t bus_cfg = {
            .i2c_port = I2C_NUM_1,
            .sda_io_num = BSP_PIN_I2C1_SDA,
            .scl_io_num = BSP_PIN_I2C1_SCL,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_bus1);
        if (err != ESP_OK) return err;
    }

    if (!s_imu && i2c_master_probe(s_bus1, I2C_ADDR_LSM6DS3, 50) == ESP_OK) {
        const i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = I2C_ADDR_LSM6DS3,
            .scl_speed_hz = BSP_I2C1_FREQ_HZ,
        };
        if (i2c_master_bus_add_device(s_bus1, &cfg, &s_imu) == ESP_OK) {
            uint8_t who = 0;
            reg_read(s_imu, LSM6DS3_REG_WHOAMI, &who, 1);
            /* 104 Hz +/-2g accel (0x40) and 104 Hz 250 dps gyro (0x40). */
            reg_write_u8(s_imu, LSM6DS3_REG_CTRL1, 0x40);
            reg_write_u8(s_imu, LSM6DS3_REG_CTRL2, 0x40);
            vTaskDelay(pdMS_TO_TICKS(30));
            ESP_LOGI(TAG, "LSM6DS3TR-C ready (WHO_AM_I=0x%02X)", who);
        }
    }

    if (!s_bq && i2c_master_probe(s_bus1, I2C_ADDR_BQ27220, 50) == ESP_OK) {
        const i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = I2C_ADDR_BQ27220,
            .scl_speed_hz = BSP_I2C1_FREQ_HZ,
        };
        if (i2c_master_bus_add_device(s_bus1, &cfg, &s_bq) == ESP_OK) {
            ESP_LOGI(TAG, "BQ27220 fuel gauge ready");
        }
    }

    return (s_imu != NULL) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t sticky_imu_read(sticky_imu_sample_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    out->valid = false;
    if (!s_imu) return ESP_ERR_INVALID_STATE;

    uint8_t raw_g[6] = {0};
    uint8_t raw_xl[6] = {0};
    esp_err_t eg = reg_read(s_imu, LSM6DS3_REG_OUTX_L_G, raw_g, sizeof(raw_g));
    esp_err_t ex = reg_read(s_imu, LSM6DS3_REG_OUTX_L_XL, raw_xl, sizeof(raw_xl));
    if (eg != ESP_OK || ex != ESP_OK) {
        return (ex != ESP_OK) ? ex : eg;
    }

    int16_t gx = (int16_t)(raw_g[0] | (raw_g[1] << 8));
    int16_t gy = (int16_t)(raw_g[2] | (raw_g[3] << 8));
    int16_t gz = (int16_t)(raw_g[4] | (raw_g[5] << 8));
    int16_t ax = (int16_t)(raw_xl[0] | (raw_xl[1] << 8));
    int16_t ay = (int16_t)(raw_xl[2] | (raw_xl[3] << 8));
    int16_t az = (int16_t)(raw_xl[4] | (raw_xl[5] << 8));

    out->gx_dps = gx * 0.00875f;
    out->gy_dps = gy * 0.00875f;
    out->gz_dps = gz * 0.00875f;
    out->ax_g = ax * 0.000061f;
    out->ay_g = ay * 0.000061f;
    out->az_g = az * 0.000061f;
    out->valid = true;
    return ESP_OK;
}

esp_err_t sticky_battery_read(sticky_battery_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    out->gauge_valid = false;
    out->soc_pct = 0;
    out->voltage_mv = 0;
    out->ext_power = sticky_ext_power_present();

    if (!s_bq) return ESP_ERR_INVALID_STATE;

    uint8_t v_buf[2] = {0};
    uint8_t s_buf[2] = {0};
    esp_err_t ev = reg_read(s_bq, BQ27220_REG_VOLT, v_buf, 2);
    esp_err_t es = reg_read(s_bq, BQ27220_REG_SOC, s_buf, 2);
    if (ev != ESP_OK || es != ESP_OK) {
        return (es != ESP_OK) ? es : ev;
    }

    uint16_t soc = (uint16_t)(s_buf[0] | (s_buf[1] << 8));
    if (soc > 100) soc = 100;
    out->soc_pct = (uint8_t)soc;
    out->voltage_mv = (uint16_t)(v_buf[0] | (v_buf[1] << 8));
    out->gauge_valid = true;
    return ESP_OK;
}
