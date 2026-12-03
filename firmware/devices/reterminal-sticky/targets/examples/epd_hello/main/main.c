/*
 * PaperCrate M0 Hardware Diagnostic PoC for Seeed Studio reTerminal Sticky.
 *
 * Hardware facts & pin sources:
 * - devices/reterminal-sticky/AGENTS.md
 * - devices/reterminal-sticky/targets/bsp/include/bsp_pins.h
 * - devices/reterminal-sticky/targets/bsp/include/bsp_epd.h
 * - devices/reterminal-sticky/reference/display-battery-percentage.md
 * - devices/reterminal-sticky/reference/imu-orientation-monitoring.md
 */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bsp_epd.h"
#include "bsp_pins.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "m0_hw_poc";

/* Power rail latch pins from bsp_pins.h / AGENTS.md: must be HIGH at boot. */
#define STICKY_PIN_PWR_HOLD  45
#define STICKY_PIN_PWR_LOCK  46
#define STICKY_PIN_EXT_PWR   9

/* I2C1 device addresses from devices/reterminal-sticky/AGENTS.md. */
#define I2C_ADDR_SHT40       0x44
#define I2C_ADDR_PCF8563     0x51
#define I2C_ADDR_BQ27220     0x55
#define I2C_ADDR_LSM6DS3_A   0x6A
#define I2C_ADDR_LSM6DS3_B   0x6B

/* GT911 touch addresses from bsp_pins.h. */
#define I2C_ADDR_GT911_A     0x5D
#define I2C_ADDR_GT911_B     0x14

static void init_power_and_keys(void)
{
    /* Drive HOLD (GPIO45) and LOCK (GPIO46) HIGH immediately; leave GPIO39 untouched (unverified). */
    const gpio_config_t pwr_out = {
        .pin_bit_mask = (1ULL << STICKY_PIN_PWR_HOLD) | (1ULL << STICKY_PIN_PWR_LOCK),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&pwr_out));
    ESP_ERROR_CHECK(gpio_set_level(STICKY_PIN_PWR_HOLD, 1));
    ESP_ERROR_CHECK(gpio_set_level(STICKY_PIN_PWR_LOCK, 1));

    const gpio_config_t ext_in = {
        .pin_bit_mask = (1ULL << STICKY_PIN_EXT_PWR),
        .mode = GPIO_MODE_INPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&ext_in));

    /* Keys: AI (GPIO4), Up (GPIO5), Down (GPIO6), active low with internal pull-ups. */
    const gpio_config_t keys_in = {
        .pin_bit_mask = (1ULL << BSP_PIN_KEY_AI) | (1ULL << BSP_PIN_KEY_UP) | (1ULL << BSP_PIN_KEY_DOWN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&keys_in));

    ESP_LOGI(TAG, "Power latch HIGH (GPIO45=1, GPIO46=1), ext_pwr(GPIO9)=%d",
             gpio_get_level(STICKY_PIN_EXT_PWR));
}

static void log_memory_info(void)
{
    uint32_t flash_size = 0;
    esp_err_t err = esp_flash_get_size(NULL, &flash_size);
    size_t psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "Flash size=%lu MB (err=%s), PSRAM total=%u bytes, free=%u bytes",
             (unsigned long)(flash_size / (1024 * 1024)),
             esp_err_to_name(err),
             (unsigned int)psram_total,
             (unsigned int)psram_free);
}

static void probe_epd_panel_id(void)
{
    /* Panel ID cmd 0x70 check per devices/reterminal-sticky/AGENTS.md (0x07 = SSD2677, else SSD1677). */
    const gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << BSP_PIN_EPD_EN) | (1ULL << BSP_PIN_EPD_RST) |
                        (1ULL << BSP_PIN_EPD_DC) | (1ULL << BSP_PIN_EPD_CS),
        .mode = GPIO_MODE_OUTPUT,
    };
    const gpio_config_t busy_cfg = {
        .pin_bit_mask = (1ULL << BSP_PIN_EPD_BUSY),
        .mode = GPIO_MODE_INPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&out_cfg));
    ESP_ERROR_CHECK(gpio_config(&busy_cfg));

    gpio_set_level(BSP_PIN_EPD_CS, 1);
    gpio_set_level(BSP_PIN_EPD_DC, 0);
    gpio_set_level(BSP_PIN_EPD_EN, 1);
    gpio_set_level(BSP_PIN_EPD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(15));
    gpio_set_level(BSP_PIN_EPD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(15));

    int64_t deadline = esp_timer_get_time() + 3000000LL;
    while (gpio_get_level(BSP_PIN_EPD_BUSY) == 1 && esp_timer_get_time() < deadline) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    const spi_bus_config_t bus = {
        .sclk_io_num = BSP_PIN_EPD_SCLK,
        .mosi_io_num = BSP_PIN_EPD_MOSI,
        .miso_io_num = BSP_PIN_EPD_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4000,
    };
    const spi_device_interface_config_t dev = {
        .mode = 0,
        .clock_speed_hz = 4 * 1000 * 1000,
        .spics_io_num = -1, /* Manual CS keeps CS low across DC=0 cmd and DC=1 read. */
        .queue_size = 1,
        .flags = SPI_DEVICE_3WIRE | SPI_DEVICE_HALFDUPLEX,
    };

    spi_device_handle_t spi = NULL;
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &dev, &spi));

    uint8_t cmd = 0x70;
    uint8_t rx[2] = {0, 0};

    gpio_set_level(BSP_PIN_EPD_CS, 0);
    gpio_set_level(BSP_PIN_EPD_DC, 0);
    spi_transaction_t t_cmd = {.length = 8, .tx_buffer = &cmd};
    ESP_ERROR_CHECK(spi_device_polling_transmit(spi, &t_cmd));

    gpio_set_level(BSP_PIN_EPD_DC, 1);
    spi_transaction_t t_rx = {.length = 0, .rxlength = 16, .rx_buffer = rx};
    ESP_ERROR_CHECK(spi_device_polling_transmit(spi, &t_rx));
    gpio_set_level(BSP_PIN_EPD_CS, 1);

    ESP_LOGI(TAG, "EPD cmd 0x70 read -> byte0=0x%02X byte1=0x%02X (%s)",
             rx[0], rx[1],
             (rx[0] == 0x07) ? "SSD2677 detected" : "non-0x07 (SSD1677 candidate)");

    ESP_ERROR_CHECK(spi_bus_remove_device(spi));
    ESP_ERROR_CHECK(spi_bus_free(SPI2_HOST));
}

static void draw_gray4_test_card(uint8_t *frame)
{
    /* Gray4: 2 bpp MSB first, 0=black .. 3=white, logical portrait 480x800. */
    memset(frame, 0xFF, BSP_EPD_GRAY4_FRAME_BYTES);
    for (int y = 0; y < BSP_EPD_HEIGHT; y++) {
        for (int x = 0; x < BSP_EPD_WIDTH; x++) {
            uint8_t g = 3;
            bool border = x < 6 || y < 6 || x >= BSP_EPD_WIDTH - 6 || y >= BSP_EPD_HEIGHT - 6;
            if (border) {
                g = 0;
            } else if (y < 400) {
                /* Four vertical gray bands: black(0), dark(1), light(2), white(3). */
                g = (uint8_t)((x * 4) / BSP_EPD_WIDTH);
            } else {
                /* Fine checkerboard of alternating gray levels. */
                int cell = ((x / 40) + ((y - 400) / 40)) % 4;
                g = (uint8_t)cell;
            }
            int shift = 6 - 2 * (x & 3);
            size_t idx = (size_t)y * BSP_EPD_GRAY4_ROW_BYTES + (x / 4);
            frame[idx] = (uint8_t)((frame[idx] & ~(0x03 << shift)) | ((g & 0x03) << shift));
        }
    }
}

static void draw_mono_test_card(uint8_t *frame, bool phase_b)
{
    /* Mono: 1 bpp MSB first, 1=white, 0=black, logical portrait 480x800. */
    memset(frame, 0xFF, BSP_EPD_FRAME_BYTES);
    for (int y = 0; y < BSP_EPD_HEIGHT; y++) {
        for (int x = 0; x < BSP_EPD_WIDTH; x++) {
            bool border = x < 6 || y < 6 || x >= BSP_EPD_WIDTH - 6 || y >= BSP_EPD_HEIGHT - 6;
            bool box = (x >= 80 && x < 400 && y >= 120 && y < 440);
            bool stripe = ((x + y) / 24) % 2 == (phase_b ? 1 : 0);
            bool checker = ((x / 48) + (y / 48)) % 2 == (phase_b ? 0 : 1);
            bool black = border || (box ? stripe : (y > 520 && checker));
            if (black) {
                frame[(size_t)y * BSP_EPD_ROW_BYTES + (x / 8)] &= (uint8_t)~(0x80 >> (x & 7));
            }
        }
    }
}

static void benchmark_epd_refreshes(void)
{
    ESP_ERROR_CHECK(bsp_epd_init());

    uint8_t *gray4 = heap_caps_malloc(BSP_EPD_GRAY4_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    uint8_t *mono1 = heap_caps_malloc(BSP_EPD_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    uint8_t *mono2 = heap_caps_malloc(BSP_EPD_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    if (!gray4 || !mono1 || !mono2) {
        ESP_LOGE(TAG, "PSRAM alloc failed for framebuffers");
        return;
    }

    draw_gray4_test_card(gray4);
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = bsp_epd_update_gray4(gray4);
    ESP_LOGI(TAG, "BENCH gray4 full: err=%s elapsed=%d ms",
             esp_err_to_name(err), (int)((esp_timer_get_time() - t0) / 1000));

    vTaskDelay(pdMS_TO_TICKS(1500));
    draw_mono_test_card(mono1, false);
    t0 = esp_timer_get_time();
    err = bsp_epd_update(mono1, NULL, true);
    ESP_LOGI(TAG, "BENCH mono full:  err=%s elapsed=%d ms",
             esp_err_to_name(err), (int)((esp_timer_get_time() - t0) / 1000));

    vTaskDelay(pdMS_TO_TICKS(1500));
    draw_mono_test_card(mono2, true);
    t0 = esp_timer_get_time();
    err = bsp_epd_update(mono2, mono1, false);
    ESP_LOGI(TAG, "BENCH mono fast:  err=%s elapsed=%d ms",
             esp_err_to_name(err), (int)((esp_timer_get_time() - t0) / 1000));

    vTaskDelay(pdMS_TO_TICKS(1500));
    t0 = esp_timer_get_time();
    err = bsp_epd_update_gray4(gray4);
    ESP_LOGI(TAG, "BENCH gray4 restore: err=%s elapsed=%d ms",
             esp_err_to_name(err), (int)((esp_timer_get_time() - t0) / 1000));

    free(gray4);
    free(mono1);
    free(mono2);
}

static esp_err_t i2c_reg_read(i2c_master_dev_handle_t dev, const uint8_t *reg, size_t reg_len,
                              uint8_t *out, size_t out_len)
{
    return i2c_master_transmit_receive(dev, reg, reg_len, out, out_len, 100);
}

static esp_err_t i2c_reg_write_u8(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(dev, buf, sizeof(buf), 100);
}

static void init_i2c1_sensors(i2c_master_dev_handle_t *out_imu)
{
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_1,
        .sda_io_num = BSP_PIN_I2C1_SDA,
        .scl_io_num = BSP_PIN_I2C1_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus1 = NULL;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus1));

    const uint8_t addrs[] = {
        I2C_ADDR_SHT40,
        I2C_ADDR_PCF8563,
        I2C_ADDR_BQ27220,
        I2C_ADDR_LSM6DS3_A,
        I2C_ADDR_LSM6DS3_B,
    };
    const char *names[] = {"SHT40", "PCF8563", "BQ27220", "LSM6DS3_6A", "LSM6DS3_6B"};

    bool has_bq = false;
    uint8_t imu_addr = 0;

    for (size_t i = 0; i < sizeof(addrs); i++) {
        esp_err_t p = i2c_master_probe(bus1, addrs[i], 50);
        ESP_LOGI(TAG, "I2C1 probe 0x%02X (%s): %s", addrs[i], names[i],
                 p == ESP_OK ? "ACK" : esp_err_to_name(p));
        if (p == ESP_OK) {
            if (addrs[i] == I2C_ADDR_BQ27220) has_bq = true;
            if ((addrs[i] == I2C_ADDR_LSM6DS3_A || addrs[i] == I2C_ADDR_LSM6DS3_B) && imu_addr == 0) {
                imu_addr = addrs[i];
            }
        }
    }

    if (has_bq) {
        const i2c_device_config_t bq_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = I2C_ADDR_BQ27220,
            .scl_speed_hz = BSP_I2C1_FREQ_HZ,
        };
        i2c_master_dev_handle_t bq = NULL;
        if (i2c_master_bus_add_device(bus1, &bq_cfg, &bq) == ESP_OK) {
            uint8_t reg_v = 0x08, reg_soc = 0x2C;
            uint8_t v_buf[2] = {0}, soc_buf[2] = {0};
            esp_err_t ev = i2c_reg_read(bq, &reg_v, 1, v_buf, 2);
            esp_err_t es = i2c_reg_read(bq, &reg_soc, 1, soc_buf, 2);
            uint16_t mv = (uint16_t)(v_buf[0] | (v_buf[1] << 8));
            uint16_t soc = (uint16_t)(soc_buf[0] | (soc_buf[1] << 8));
            ESP_LOGI(TAG, "BQ27220 voltage=%u mV (%s), SOC=%u%% (%s)",
                     mv, esp_err_to_name(ev), soc, esp_err_to_name(es));
        }
    }

    if (imu_addr != 0) {
        const i2c_device_config_t imu_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = imu_addr,
            .scl_speed_hz = BSP_I2C1_FREQ_HZ,
        };
        i2c_master_dev_handle_t imu = NULL;
        if (i2c_master_bus_add_device(bus1, &imu_cfg, &imu) == ESP_OK) {
            uint8_t reg_who = 0x0F, who = 0;
            esp_err_t ew = i2c_reg_read(imu, &reg_who, 1, &who, 1);
            /* CTRL1_XL (0x10): 0x40 = 104 Hz, +/-2g; CTRL2_G (0x11): 0x40 = 104 Hz, 250 dps. */
            esp_err_t ec1 = i2c_reg_write_u8(imu, 0x10, 0x40);
            esp_err_t ec2 = i2c_reg_write_u8(imu, 0x11, 0x40);
            vTaskDelay(pdMS_TO_TICKS(50));
            ESP_LOGI(TAG, "LSM6DS3TR-C @0x%02X WHO_AM_I=0x%02X (%s), cfg=%s/%s",
                     imu_addr, who, esp_err_to_name(ew),
                     esp_err_to_name(ec1), esp_err_to_name(ec2));
            *out_imu = imu;
        }
    }
}

static void init_i2c0_touch(i2c_master_dev_handle_t *out_touch)
{
    /* GT911 power/reset sequence for address 0x5D (INT held low during RST rising edge). */
    const gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << BSP_PIN_TOUCH_PWR) | (1ULL << BSP_PIN_TOUCH_RST) | (1ULL << BSP_PIN_TOUCH_INT),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&out_cfg));
    gpio_set_level(BSP_PIN_TOUCH_PWR, 1);
    gpio_set_level(BSP_PIN_TOUCH_INT, 0);
    gpio_set_level(BSP_PIN_TOUCH_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(15));
    gpio_set_level(BSP_PIN_TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(60));

    const gpio_config_t int_in = {
        .pin_bit_mask = (1ULL << BSP_PIN_TOUCH_INT),
        .mode = GPIO_MODE_INPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&int_in));

    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BSP_PIN_I2C0_SDA,
        .scl_io_num = BSP_PIN_I2C0_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus0 = NULL;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus0));

    esp_err_t p5d = i2c_master_probe(bus0, I2C_ADDR_GT911_A, 50);
    esp_err_t p14 = i2c_master_probe(bus0, I2C_ADDR_GT911_B, 50);
    ESP_LOGI(TAG, "I2C0 GT911 probe 0x5D=%s, 0x14=%s",
             p5d == ESP_OK ? "ACK" : esp_err_to_name(p5d),
             p14 == ESP_OK ? "ACK" : esp_err_to_name(p14));

    uint8_t touch_addr = (p5d == ESP_OK) ? I2C_ADDR_GT911_A : ((p14 == ESP_OK) ? I2C_ADDR_GT911_B : 0);
    if (touch_addr != 0) {
        const i2c_device_config_t t_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = touch_addr,
            .scl_speed_hz = 100000,
        };
        i2c_master_dev_handle_t touch = NULL;
        if (i2c_master_bus_add_device(bus0, &t_cfg, &touch) == ESP_OK) {
            const uint8_t reg_id[2] = {0x81, 0x40};
            uint8_t id[5] = {0};
            esp_err_t er = i2c_reg_read(touch, reg_id, 2, id, 4);
            ESP_LOGI(TAG, "GT911 @0x%02X ProductID='%c%c%c%c' (%02X %02X %02X %02X, %s)",
                     touch_addr,
                     (id[0] >= 32 && id[0] < 127) ? id[0] : '?',
                     (id[1] >= 32 && id[1] < 127) ? id[1] : '?',
                     (id[2] >= 32 && id[2] < 127) ? id[2] : '?',
                     (id[3] >= 32 && id[3] < 127) ? id[3] : '?',
                     id[0], id[1], id[2], id[3], esp_err_to_name(er));
            *out_touch = touch;
        }
    }
}

void app_main(void)
{
    init_power_and_keys();
    log_memory_info();
    probe_epd_panel_id();
    benchmark_epd_refreshes();

    i2c_master_dev_handle_t imu = NULL;
    i2c_master_dev_handle_t touch = NULL;
    init_i2c1_sensors(&imu);
    init_i2c0_touch(&touch);

    ESP_LOGI(TAG, "Entering live telemetry loop (500 ms interval)");
    for (;;) {
        float ax = 0, ay = 0, az = 0;
        if (imu) {
            const uint8_t reg_xl = 0x28;
            uint8_t raw[6] = {0};
            if (i2c_reg_read(imu, &reg_xl, 1, raw, 6) == ESP_OK) {
                int16_t rx = (int16_t)(raw[0] | (raw[1] << 8));
                int16_t ry = (int16_t)(raw[2] | (raw[3] << 8));
                int16_t rz = (int16_t)(raw[4] | (raw[5] << 8));
                ax = rx * 0.000061f;
                ay = ry * 0.000061f;
                az = rz * 0.000061f;
            }
        }

        int touch_n = -1;
        uint16_t tx = 0, ty = 0;
        if (touch) {
            const uint8_t reg_st[2] = {0x81, 0x4E};
            uint8_t st = 0;
            if (i2c_reg_read(touch, reg_st, 2, &st, 1) == ESP_OK && (st & 0x80)) {
                touch_n = st & 0x0F;
                if (touch_n > 0) {
                    const uint8_t reg_pt[2] = {0x81, 0x50};
                    uint8_t pt[4] = {0};
                    if (i2c_reg_read(touch, reg_pt, 2, pt, 4) == ESP_OK) {
                        tx = (uint16_t)(pt[0] | (pt[1] << 8));
                        ty = (uint16_t)(pt[2] | (pt[3] << 8));
                    }
                }
                const uint8_t clr[3] = {0x81, 0x4E, 0x00};
                i2c_master_transmit(touch, clr, sizeof(clr), 50);
            }
        }

        ESP_LOGI(TAG, "TELEM imu=(%.3f, %.3f, %.3f)g keys=(AI:%d UP:%d DN:%d) ext=%d touch=(n=%d x=%u y=%u)",
                 ax, ay, az,
                 gpio_get_level(BSP_PIN_KEY_AI),
                 gpio_get_level(BSP_PIN_KEY_UP),
                 gpio_get_level(BSP_PIN_KEY_DOWN),
                 gpio_get_level(STICKY_PIN_EXT_PWR),
                 touch_n, tx, ty);

        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
