#include "sticky_i2c1.h"

#include "bsp_pins.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sticky_power.h"

static const char *TAG = "sticky_i2c1";

#define I2C_ADDR_BQ27220       0x55
#define I2C_ADDR_LSM6DS3       0x6A

#define LSM6DS3_REG_WHOAMI     0x0F
#define LSM6DS3_REG_CTRL1_XL   0x10
#define LSM6DS3_REG_CTRL2_G    0x11
#define LSM6DS3_REG_CTRL3_C    0x12
#define LSM6DS3_REG_CTRL6_C    0x15
#define LSM6DS3_REG_WAKE_SRC   0x1B
#define LSM6DS3_REG_OUTX_L_G   0x22
#define LSM6DS3_REG_OUTX_L_XL  0x28
#define LSM6DS3_REG_TAP_CFG    0x58
#define LSM6DS3_REG_WAKE_THS   0x5B
#define LSM6DS3_REG_WAKE_DUR   0x5C
#define LSM6DS3_REG_MD1_CFG    0x5E
#define LSM6DS3_REG_MD2_CFG    0x5F

#define BQ27220_REG_VOLT       0x08
#define BQ27220_REG_CURR       0x0C
#define BQ27220_REG_AVG_CURR   0x14
#define BQ27220_REG_SOC        0x2C

static i2c_master_bus_handle_t s_bus1;
static i2c_master_dev_handle_t s_imu;
static i2c_master_dev_handle_t s_bq;
static bool s_gyro_active = true;
static bool s_imu_irq_attached;
static TaskHandle_t s_imu_notify_task;
static uint32_t s_imu_notify_bit;

static esp_err_t reg_read(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *out, size_t len)
{
    return i2c_master_transmit_receive(dev, &reg, 1, out, len, 100);
}

static esp_err_t reg_write_u8(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(dev, buf, sizeof(buf), 100);
}

static void IRAM_ATTR imu_gpio_isr(void *arg)
{
    (void)arg;
    TaskHandle_t task = s_imu_notify_task;
    uint32_t bit = s_imu_notify_bit;
    if (task && bit) {
        BaseType_t hpw = pdFALSE;
        xTaskNotifyFromISR(task, bit, eSetBits, &hpw);
        if (hpw) portYIELD_FROM_ISR();
    }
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
        gpio_sleep_sel_dis(BSP_PIN_I2C1_SDA);
        gpio_sleep_sel_dis(BSP_PIN_I2C1_SCL);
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
            /* Reset interrupt routing first, then start in 104 Hz HP accel+gyro for boot settle. */
            reg_write_u8(s_imu, LSM6DS3_REG_MD1_CFG, 0x00);
            reg_write_u8(s_imu, LSM6DS3_REG_MD2_CFG, 0x00);
            reg_write_u8(s_imu, LSM6DS3_REG_CTRL3_C, 0x64); /* BDU=1, H_LACTIVE=1, PP_OD=0, IF_INC=1 */
            reg_write_u8(s_imu, LSM6DS3_REG_CTRL6_C, 0x00);
            reg_write_u8(s_imu, LSM6DS3_REG_CTRL1_XL, 0x40);
            reg_write_u8(s_imu, LSM6DS3_REG_CTRL2_G, 0x40);
            s_gyro_active = true;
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

esp_err_t sticky_imu_set_gyro_active(bool active)
{
    if (!s_imu) return ESP_ERR_INVALID_STATE;
    if (s_gyro_active == active) return ESP_OK;

    esp_err_t err;
    if (active) {
        err = reg_write_u8(s_imu, LSM6DS3_REG_CTRL6_C, 0x00);   /* HP accel */
        if (err == ESP_OK) err = reg_write_u8(s_imu, LSM6DS3_REG_CTRL1_XL, 0x40); /* 104 Hz +/-2g */
        if (err == ESP_OK) err = reg_write_u8(s_imu, LSM6DS3_REG_CTRL2_G, 0x40);  /* 104 Hz 250 dps */
    } else {
        err = reg_write_u8(s_imu, LSM6DS3_REG_CTRL2_G, 0x00);   /* Gyro Power-Down */
        if (err == ESP_OK) err = reg_write_u8(s_imu, LSM6DS3_REG_CTRL6_C, 0x10);  /* XL_HM_MODE=1 LP */
        if (err == ESP_OK) err = reg_write_u8(s_imu, LSM6DS3_REG_CTRL1_XL, 0x20); /* 26 Hz +/-2g LP */
    }
    if (err == ESP_OK) {
        s_gyro_active = active;
        ESP_LOGI(TAG, "IMU mode -> %s", active ? "ACTIVE(104Hz accel+gyro)" : "LP_REST(26Hz accel, gyro off)");
    }
    return err;
}

bool sticky_imu_is_gyro_active(void)
{
    return s_gyro_active;
}

esp_err_t sticky_imu_enable_motion_irq(TaskHandle_t notify_task, uint32_t notify_bit)
{
    if (!s_imu) return ESP_ERR_INVALID_STATE;

    const gpio_config_t int_cfg = {
        .pin_bit_mask = (1ULL << STICKY_PIN_IMU_INT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    esp_err_t err = gpio_config(&int_cfg);
    if (err != ESP_OK) return err;

    /* Route Wake-on-Motion (~125 mg) to INT1/INT2, active-LOW push-pull. */
    err = reg_write_u8(s_imu, LSM6DS3_REG_CTRL3_C, 0x64);
    if (err == ESP_OK) err = reg_write_u8(s_imu, LSM6DS3_REG_TAP_CFG, 0x80);
    if (err == ESP_OK) err = reg_write_u8(s_imu, LSM6DS3_REG_WAKE_DUR, 0x00);
    if (err == ESP_OK) err = reg_write_u8(s_imu, LSM6DS3_REG_WAKE_THS, 0x04);
    if (err == ESP_OK) err = reg_write_u8(s_imu, LSM6DS3_REG_MD1_CFG, 0x20);
    if (err == ESP_OK) err = reg_write_u8(s_imu, LSM6DS3_REG_MD2_CFG, 0x20);
    if (err != ESP_OK) return err;

    uint8_t src = 0;
    reg_read(s_imu, LSM6DS3_REG_WAKE_SRC, &src, 1);

    s_imu_notify_task = notify_task;
    s_imu_notify_bit = notify_bit;
    if (!s_imu_irq_attached) {
        esp_err_t isr_err = gpio_isr_handler_add(STICKY_PIN_IMU_INT, imu_gpio_isr, NULL);
        if (isr_err == ESP_OK) {
            s_imu_irq_attached = true;
        }
    }

    int lvl = gpio_get_level(STICKY_PIN_IMU_INT);
    gpio_sleep_sel_dis(STICKY_PIN_IMU_INT);
    ESP_LOGI(TAG, "IMU motion IRQ enabled on GPIO%d (idle=%d)", STICKY_PIN_IMU_INT, lvl);
    return ESP_OK;
}

bool sticky_imu_prepare_deep_sleep_wom(void)
{
    if (!s_imu) return false;

    if (s_imu_irq_attached) {
        gpio_isr_handler_remove(STICKY_PIN_IMU_INT);
        s_imu_irq_attached = false;
    }

    /* 12.5 Hz ultra-low-power accel (~20-30 uA), gyro off, active-LOW WoM (~187.5 mg). */
    reg_write_u8(s_imu, LSM6DS3_REG_CTRL2_G, 0x00);
    reg_write_u8(s_imu, LSM6DS3_REG_CTRL6_C, 0x10);
    reg_write_u8(s_imu, LSM6DS3_REG_CTRL1_XL, 0x10);
    reg_write_u8(s_imu, LSM6DS3_REG_CTRL3_C, 0x64);
    reg_write_u8(s_imu, LSM6DS3_REG_TAP_CFG, 0x80);
    reg_write_u8(s_imu, LSM6DS3_REG_WAKE_DUR, 0x00);
    reg_write_u8(s_imu, LSM6DS3_REG_WAKE_THS, 0x06);
    reg_write_u8(s_imu, LSM6DS3_REG_MD1_CFG, 0x20);
    reg_write_u8(s_imu, LSM6DS3_REG_MD2_CFG, 0x20);
    s_gyro_active = false;

    uint8_t src = 0;
    reg_read(s_imu, LSM6DS3_REG_WAKE_SRC, &src, 1);
    vTaskDelay(pdMS_TO_TICKS(80));
    reg_read(s_imu, LSM6DS3_REG_WAKE_SRC, &src, 1);

    int lvl = gpio_get_level(STICKY_PIN_IMU_INT);
    if (lvl != 1) {
        ESP_LOGW(TAG, "IMU_INT GPIO%d stuck LOW (src=0x%02X); disabling IMU EXT1 wake", STICKY_PIN_IMU_INT, src);
        sticky_imu_power_down();
        return false;
    }
    return true;
}

void sticky_imu_power_down(void)
{
    if (s_imu_irq_attached) {
        gpio_isr_handler_remove(STICKY_PIN_IMU_INT);
        s_imu_irq_attached = false;
    }
    if (!s_imu) return;

    reg_write_u8(s_imu, LSM6DS3_REG_MD1_CFG, 0x00);
    reg_write_u8(s_imu, LSM6DS3_REG_MD2_CFG, 0x00);
    reg_write_u8(s_imu, LSM6DS3_REG_TAP_CFG, 0x00);
    reg_write_u8(s_imu, LSM6DS3_REG_CTRL2_G, 0x00);
    reg_write_u8(s_imu, LSM6DS3_REG_CTRL1_XL, 0x00);
    s_gyro_active = false;
}

esp_err_t sticky_imu_read(sticky_imu_sample_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    out->valid = false;
    if (!s_imu) return ESP_ERR_INVALID_STATE;

    uint8_t raw_xl[6] = {0};
    esp_err_t ex = reg_read(s_imu, LSM6DS3_REG_OUTX_L_XL, raw_xl, sizeof(raw_xl));
    if (ex != ESP_OK) return ex;

    int16_t ax = (int16_t)(raw_xl[0] | (raw_xl[1] << 8));
    int16_t ay = (int16_t)(raw_xl[2] | (raw_xl[3] << 8));
    int16_t az = (int16_t)(raw_xl[4] | (raw_xl[5] << 8));
    out->ax_g = ax * 0.000061f;
    out->ay_g = ay * 0.000061f;
    out->az_g = az * 0.000061f;

    if (s_gyro_active) {
        uint8_t raw_g[6] = {0};
        esp_err_t eg = reg_read(s_imu, LSM6DS3_REG_OUTX_L_G, raw_g, sizeof(raw_g));
        if (eg != ESP_OK) return eg;
        int16_t gx = (int16_t)(raw_g[0] | (raw_g[1] << 8));
        int16_t gy = (int16_t)(raw_g[2] | (raw_g[3] << 8));
        int16_t gz = (int16_t)(raw_g[4] | (raw_g[5] << 8));
        out->gx_dps = gx * 0.00875f;
        out->gy_dps = gy * 0.00875f;
        out->gz_dps = gz * 0.00875f;
    } else {
        out->gx_dps = 0.0f;
        out->gy_dps = 0.0f;
        out->gz_dps = 0.0f;
    }

    out->valid = true;
    return ESP_OK;
}

esp_err_t sticky_battery_read(sticky_battery_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    out->gauge_valid = false;
    out->soc_pct = 0;
    out->voltage_mv = 0;
    out->current_ma = 0;
    out->avg_current_ma = 0;
    out->ext_power = sticky_ext_power_present();

    if (!s_bq) return ESP_ERR_INVALID_STATE;

    uint8_t v_buf[2] = {0};
    uint8_t s_buf[2] = {0};
    uint8_t c_buf[2] = {0};
    uint8_t a_buf[2] = {0};
    esp_err_t ev = reg_read(s_bq, BQ27220_REG_VOLT, v_buf, 2);
    esp_err_t es = reg_read(s_bq, BQ27220_REG_SOC, s_buf, 2);
    if (ev != ESP_OK || es != ESP_OK) {
        return (es != ESP_OK) ? es : ev;
    }
    if (reg_read(s_bq, BQ27220_REG_CURR, c_buf, 2) == ESP_OK) {
        out->current_ma = (int16_t)(c_buf[0] | (c_buf[1] << 8));
    }
    if (reg_read(s_bq, BQ27220_REG_AVG_CURR, a_buf, 2) == ESP_OK) {
        out->avg_current_ma = (int16_t)(a_buf[0] | (a_buf[1] << 8));
    }

    uint16_t soc = (uint16_t)(s_buf[0] | (s_buf[1] << 8));
    if (soc > 100) soc = 100;
    out->soc_pct = (uint8_t)soc;
    out->voltage_mv = (uint16_t)(v_buf[0] | (v_buf[1] << 8));
    out->gauge_valid = true;
    return ESP_OK;
}
