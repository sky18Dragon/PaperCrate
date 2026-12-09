#include "sticky_touch.h"

#include <stdlib.h>

#include "bsp_epd.h"
#include "bsp_pins.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "sticky_touch";

#define I2C_ADDR_GT911_A      0x5D
#define I2C_ADDR_GT911_B      0x14
#define SWIPE_MIN_PX          120
#define TRACK_RELEASE_TMO_US  300000LL
#define IDLE_POLL_FALLBACK_US 500000LL

static i2c_master_bus_handle_t s_bus0;
static i2c_master_dev_handle_t s_touch;

static bool s_tracking;
static int32_t s_start_x;
static int32_t s_start_y;
static int32_t s_last_x;
static int32_t s_last_y;
static int64_t s_last_touch_us;
static int64_t s_last_poll_us;

static volatile bool s_irq_pending;
static portMUX_TYPE s_irq_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_irq_attached;
static TaskHandle_t s_notify_task;
static uint32_t s_notify_bit;

static void IRAM_ATTR touch_gpio_isr(void *arg)
{
    (void)arg;
    portENTER_CRITICAL_ISR(&s_irq_lock);
    s_irq_pending = true;
    portEXIT_CRITICAL_ISR(&s_irq_lock);
    TaskHandle_t task = s_notify_task;
    uint32_t bit = s_notify_bit;
    if (task && bit) {
        BaseType_t hpw = pdFALSE;
        xTaskNotifyFromISR(task, bit, eSetBits, &hpw);
        if (hpw) portYIELD_FROM_ISR();
    }
}

static sticky_touch_event_t classify_release(bool landscape_mode)
{
    int32_t dx = s_last_x - s_start_x;
    int32_t dy = s_last_y - s_start_y;
    int32_t adx = abs(dx);
    int32_t ady = abs(dy);

    ESP_LOGI(TAG, "Touch release dx=%ld dy=%ld (landscape=%d)",
             (long)dx, (long)dy, (int)landscape_mode);

    if (adx >= SWIPE_MIN_PX && adx > 2 * ady) {
        return (dx < 0) ? TOUCH_EVT_SWIPE_LEFT : TOUCH_EVT_SWIPE_RIGHT;
    }
    if (adx < 30 && ady < 30) {
        return TOUCH_EVT_TAP;
    }
    return TOUCH_EVT_NONE;
}

esp_err_t sticky_touch_init(void)
{
    if (s_touch) return ESP_OK;

    const gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << BSP_PIN_TOUCH_PWR) | (1ULL << BSP_PIN_TOUCH_RST) | (1ULL << BSP_PIN_TOUCH_INT),
        .mode = GPIO_MODE_OUTPUT,
    };
    esp_err_t err = gpio_config(&out_cfg);
    if (err != ESP_OK) return err;

    gpio_set_level(BSP_PIN_TOUCH_PWR, 1);
    gpio_set_level(BSP_PIN_TOUCH_INT, 0);
    gpio_set_level(BSP_PIN_TOUCH_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(15));
    gpio_set_level(BSP_PIN_TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(60));

    const gpio_config_t int_in = {
        .pin_bit_mask = (1ULL << BSP_PIN_TOUCH_INT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
    };
    err = gpio_config(&int_in);
    if (err != ESP_OK) return err;

    if (!s_bus0) {
        const i2c_master_bus_config_t bus_cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = BSP_PIN_I2C0_SDA,
            .scl_io_num = BSP_PIN_I2C0_SCL,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        err = i2c_new_master_bus(&bus_cfg, &s_bus0);
        if (err != ESP_OK) return err;
    }

    uint8_t addr = 0;
    if (i2c_master_probe(s_bus0, I2C_ADDR_GT911_A, 50) == ESP_OK) addr = I2C_ADDR_GT911_A;
    else if (i2c_master_probe(s_bus0, I2C_ADDR_GT911_B, 50) == ESP_OK) addr = I2C_ADDR_GT911_B;
    if (addr == 0) return ESP_ERR_NOT_FOUND;

    const i2c_device_config_t t_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,
    };
    err = i2c_master_bus_add_device(s_bus0, &t_cfg, &s_touch);
    if (err == ESP_OK) {
        /* Keep GT911 power, reset, INT, and I2C0 pins active during Automatic Light-Sleep. */
        gpio_sleep_sel_dis(BSP_PIN_TOUCH_PWR);
        gpio_sleep_sel_dis(BSP_PIN_TOUCH_RST);
        gpio_sleep_sel_dis(BSP_PIN_TOUCH_INT);
        gpio_sleep_sel_dis(BSP_PIN_I2C0_SDA);
        gpio_sleep_sel_dis(BSP_PIN_I2C0_SCL);

        /* Clear any stale boot touch status */
        const uint8_t clr[3] = {0x81, 0x4E, 0x00};
        i2c_master_transmit(s_touch, clr, sizeof(clr), 50);
        s_irq_pending = false;
        ESP_LOGI(TAG, "GT911 touch ready at 0x%02X", addr);
    }
    return err;
}

esp_err_t sticky_touch_register_notify(TaskHandle_t notify_task, uint32_t notify_bit)
{
    if (!s_touch) return ESP_ERR_INVALID_STATE;
    s_notify_task = notify_task;
    s_notify_bit = notify_bit;

    gpio_set_intr_type(BSP_PIN_TOUCH_INT, GPIO_INTR_ANYEDGE);
    if (!s_irq_attached) {
        esp_err_t err = gpio_isr_handler_add(BSP_PIN_TOUCH_INT, touch_gpio_isr, NULL);
        if (err != ESP_OK) return err;
        s_irq_attached = true;
    }

    int idle = gpio_get_level(BSP_PIN_TOUCH_INT);
    ESP_LOGI(TAG, "GT911 interrupt registered on GPIO%d (idle=%d)", BSP_PIN_TOUCH_INT, idle);
    return ESP_OK;
}

bool sticky_touch_is_tracking(void)
{
    return s_tracking;
}

bool sticky_touch_has_pending_irq(void)
{
    return s_irq_pending;
}

sticky_touch_event_t sticky_touch_poll(bool landscape_mode)
{
    if (!s_touch) return TOUCH_EVT_NONE;
    portENTER_CRITICAL(&s_irq_lock);
    bool pending = s_irq_pending;
    s_irq_pending = false;
    portEXIT_CRITICAL(&s_irq_lock);
    int64_t now_us = esp_timer_get_time();
    if (s_irq_attached && !pending && !s_tracking &&
        now_us - s_last_poll_us < IDLE_POLL_FALLBACK_US) {
        return TOUCH_EVT_NONE;
    }
    s_last_poll_us = now_us;

    const uint8_t reg_st[2] = {0x81, 0x4E};
    uint8_t st = 0;
    if (i2c_master_transmit_receive(s_touch, reg_st, 2, &st, 1, 50) != ESP_OK) {
        return TOUCH_EVT_NONE;
    }
    if ((st & 0x80) == 0) {
        if (s_tracking && (esp_timer_get_time() - s_last_touch_us) > TRACK_RELEASE_TMO_US) {
            s_tracking = false;
            return classify_release(landscape_mode);
        }
        return TOUCH_EVT_NONE;
    }

    uint8_t n = st & 0x0F;
    sticky_touch_event_t evt = TOUCH_EVT_NONE;

    if (n > 0) {
        const uint8_t reg_pt[2] = {0x81, 0x50};
        uint8_t pt[4] = {0};
        if (i2c_master_transmit_receive(s_touch, reg_pt, 2, pt, 4, 50) == ESP_OK) {
            int32_t raw_x = (int32_t)(pt[0] | (pt[1] << 8));
            /* GT911 reports Y from bottom on Sticky; flip in portrait coordinates. */
            int32_t raw_y = (BSP_EPD_HEIGHT - 1) - (int32_t)(pt[2] | (pt[3] << 8));

            int32_t lx = landscape_mode ? raw_y : raw_x;
            int32_t ly = landscape_mode ? (BSP_EPD_WIDTH - 1 - raw_x) : raw_y;

            if (!s_tracking) {
                s_tracking = true;
                s_start_x = lx;
                s_start_y = ly;
            }
            s_last_x = lx;
            s_last_y = ly;
            s_last_touch_us = esp_timer_get_time();
        }
    } else if (s_tracking) {
        s_tracking = false;
        evt = classify_release(landscape_mode);
    }

    const uint8_t clr[3] = {0x81, 0x4E, 0x00};
    i2c_master_transmit(s_touch, clr, sizeof(clr), 50);
    return evt;
}

void sticky_touch_power_down(void)
{
    if (s_irq_attached) {
        gpio_isr_handler_remove(BSP_PIN_TOUCH_INT);
        s_irq_attached = false;
    }
    s_irq_pending = false;
    s_tracking = false;

    if (s_touch) {
        /* GT911 Command register 0x8040 = 0x05 (screen off / sleep) */
        const uint8_t sleep_cmd[3] = {0x80, 0x40, 0x05};
        i2c_master_transmit(s_touch, sleep_cmd, sizeof(sleep_cmd), 50);
        vTaskDelay(pdMS_TO_TICKS(5));
    }

    gpio_set_level(BSP_PIN_TOUCH_RST, 0);
    gpio_set_level(BSP_PIN_TOUCH_PWR, 0);
    const gpio_config_t int_idle = {
        .pin_bit_mask = (1ULL << BSP_PIN_TOUCH_INT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
    };
    gpio_config(&int_idle);
    gpio_sleep_sel_en(BSP_PIN_TOUCH_RST);
    gpio_sleep_sel_en(BSP_PIN_TOUCH_INT);
    gpio_sleep_sel_en(BSP_PIN_I2C0_SDA);
    gpio_sleep_sel_en(BSP_PIN_I2C0_SCL);
}
