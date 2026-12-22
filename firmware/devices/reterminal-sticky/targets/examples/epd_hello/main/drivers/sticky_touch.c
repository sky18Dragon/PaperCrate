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
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "sticky_touch";

#define I2C_ADDR_GT911_A      0x5D
#define I2C_ADDR_GT911_B      0x14
#define SWIPE_MIN_PX          80
#define TRACK_RELEASE_TMO_US  300000LL

/* Dedicated sampler task: gestures are captured even while the main loop blocks on HTTP or EPD refresh. */
#define SAMPLER_TRACK_MS      20U
#define SAMPLER_MIN_GAP_MS    10U
#define SAMPLER_IDLE_MS       500U
#define SAMPLER_STACK_BYTES   3072U
#define SAMPLER_PRIORITY      5
#define EVENT_QUEUE_LEN       8
#define SAMPLER_STOP_TMO_MS   200U

static i2c_master_bus_handle_t s_bus0;
static i2c_master_dev_handle_t s_touch;

/* Raw GT911 coordinates (portrait panel frame, Y already flipped); mapped to the UI orientation on release. */
static volatile bool s_tracking;
static int32_t s_start_x;
static int32_t s_start_y;
static int32_t s_last_x;
static int32_t s_last_y;
static int64_t s_last_touch_us;
static int64_t s_down_us;
static uint32_t s_samples;
static volatile bool s_landscape;

static volatile bool s_irq_attached;
static TaskHandle_t s_notify_task;
static uint32_t s_notify_bit;

static TaskHandle_t s_sampler_task;
static QueueHandle_t s_evt_queue;
static volatile bool s_sampler_run;
static TaskHandle_t s_stop_waiter;

static void IRAM_ATTR touch_gpio_isr(void *arg)
{
    (void)arg;
    /* Level-triggered (needed for light-sleep wake): mask until the sampler has read the report. */
    gpio_intr_disable(BSP_PIN_TOUCH_INT);
    TaskHandle_t task = s_sampler_task;
    if (task) {
        BaseType_t hpw = pdFALSE;
        vTaskNotifyGiveFromISR(task, &hpw);
        if (hpw) portYIELD_FROM_ISR();
    }
}

static void notify_main(void)
{
    if (s_notify_task && s_notify_bit) {
        xTaskNotify(s_notify_task, s_notify_bit, eSetBits);
    }
}

static sticky_touch_event_t classify_release(void)
{
    bool landscape = s_landscape;
    int32_t raw_dx = s_last_x - s_start_x;
    int32_t raw_dy = s_last_y - s_start_y;
    /* Portrait: (lx, ly) = (raw_x, raw_y); landscape: (lx, ly) = (raw_y, W - 1 - raw_x). */
    int32_t dx = landscape ? raw_dy : raw_dx;
    int32_t dy = landscape ? -raw_dx : raw_dy;
    int32_t adx = abs(dx);
    int32_t ady = abs(dy);

    ESP_LOGI(TAG, "Touch release dx=%ld dy=%ld (landscape=%d, %lldms, %lu samples)", (long)dx, (long)dy,
             (int)landscape, (long long)((s_last_touch_us - s_down_us) / 1000), (unsigned long)s_samples);

    if (adx >= SWIPE_MIN_PX && adx > 2 * ady) {
        return (dx < 0) ? TOUCH_EVT_SWIPE_LEFT : TOUCH_EVT_SWIPE_RIGHT;
    }
    if (adx < 30 && ady < 30) {
        return TOUCH_EVT_TAP;
    }
    return TOUCH_EVT_NONE;
}

static void finish_gesture(void)
{
    s_tracking = false;
    /* Raw GT911 coordinates (Y flipped) already equal the portrait UI frame (see classify_release). */
    sticky_touch_evt_t evt = {classify_release(), (int16_t)s_start_x, (int16_t)s_start_y};
    if (evt.type == TOUCH_EVT_TAP) {
        ESP_LOGI(TAG, "Tap at portrait (%d, %d)", (int)evt.x, (int)evt.y);
    }
    if (evt.type != TOUCH_EVT_NONE) {
        if (xQueueSend(s_evt_queue, &evt, 0) != pdTRUE) {
            ESP_LOGW(TAG, "Touch event queue full; dropping gesture");
        }
    }
    notify_main();
}

/* Read one GT911 report and advance the gesture state machine. */
static void sample_once(void)
{
    const uint8_t reg_st[2] = {0x81, 0x4E};
    uint8_t st = 0;
    if (i2c_master_transmit_receive(s_touch, reg_st, 2, &st, 1, 50) != ESP_OK) {
        return;
    }
    if ((st & 0x80) == 0) {
        if (s_tracking && (esp_timer_get_time() - s_last_touch_us) > TRACK_RELEASE_TMO_US) {
            finish_gesture();
        }
        return;
    }

    uint8_t n = st & 0x0F;
    if (n > 0) {
        const uint8_t reg_pt[2] = {0x81, 0x50};
        uint8_t pt[4] = {0};
        if (i2c_master_transmit_receive(s_touch, reg_pt, 2, pt, 4, 50) == ESP_OK) {
            int32_t raw_x = (int32_t)(pt[0] | (pt[1] << 8));
            /* GT911 reports Y from bottom on Sticky; flip in portrait coordinates. */
            int32_t raw_y = (BSP_EPD_HEIGHT - 1) - (int32_t)(pt[2] | (pt[3] << 8));
            int64_t now_us = esp_timer_get_time();
            if (!s_tracking) {
                s_start_x = raw_x;
                s_start_y = raw_y;
                s_down_us = now_us;
                s_samples = 0;
                s_tracking = true;
                notify_main();
            }
            s_last_x = raw_x;
            s_last_y = raw_y;
            s_last_touch_us = now_us;
            s_samples++;
        }
    } else if (s_tracking) {
        finish_gesture();
    }

    const uint8_t clr[3] = {0x81, 0x4E, 0x00};
    i2c_master_transmit(s_touch, clr, sizeof(clr), 50);
}

static void touch_sampler_task(void *arg)
{
    (void)arg;
    while (s_sampler_run) {
        /* INT edge wakes immediately; sample at 50 Hz while a finger is down, slow fallback when idle. */
        uint32_t wait_ms = s_tracking ? SAMPLER_TRACK_MS : SAMPLER_IDLE_MS;
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
        if (!s_sampler_run) break;
        sample_once();
        /* Re-arm after the report is consumed; the gap bounds the rate if INT is held low. */
        vTaskDelay(pdMS_TO_TICKS(SAMPLER_MIN_GAP_MS));
        if (s_irq_attached) gpio_intr_enable(BSP_PIN_TOUCH_INT);
    }
    s_tracking = false;
    TaskHandle_t waiter = s_stop_waiter;
    s_sampler_task = NULL;
    if (waiter) xTaskNotifyGive(waiter);
    vTaskDelete(NULL);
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
        ESP_LOGI(TAG, "GT911 touch ready at 0x%02X", addr);
    }
    return err;
}

esp_err_t sticky_touch_register_notify(TaskHandle_t notify_task, uint32_t notify_bit)
{
    if (!s_touch) return ESP_ERR_INVALID_STATE;
    s_notify_task = notify_task;
    s_notify_bit = notify_bit;

    if (!s_evt_queue) {
        s_evt_queue = xQueueCreate(EVENT_QUEUE_LEN, sizeof(sticky_touch_evt_t));
        if (!s_evt_queue) return ESP_ERR_NO_MEM;
    }
    if (!s_sampler_task) {
        s_sampler_run = true;
        if (xTaskCreate(touch_sampler_task, "touch_sampler", SAMPLER_STACK_BYTES, NULL,
                        SAMPLER_PRIORITY, &s_sampler_task) != pdPASS) {
            s_sampler_run = false;
            return ESP_ERR_NO_MEM;
        }
    }

    /* GT911 INT idles high and pulses low per report. A low-level interrupt doubles as the
     * Automatic Light-Sleep wake source, so the touch-down point is captured without waiting
     * for the idle fallback poll (edge interrupts are not seen while the CPU sleeps). */
    gpio_set_intr_type(BSP_PIN_TOUCH_INT, GPIO_INTR_LOW_LEVEL);
    esp_err_t err = gpio_wakeup_enable(BSP_PIN_TOUCH_INT, GPIO_INTR_LOW_LEVEL);
    if (err == ESP_OK) err = esp_sleep_enable_gpio_wakeup();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Touch light-sleep wake unavailable: %s", esp_err_to_name(err));
    }
    if (!s_irq_attached) {
        err = gpio_isr_handler_add(BSP_PIN_TOUCH_INT, touch_gpio_isr, NULL);
        if (err != ESP_OK) return err;
        s_irq_attached = true;
    }
    gpio_intr_enable(BSP_PIN_TOUCH_INT);

    int idle = gpio_get_level(BSP_PIN_TOUCH_INT);
    ESP_LOGI(TAG, "GT911 interrupt + sampler task on GPIO%d (idle=%d)", BSP_PIN_TOUCH_INT, idle);
    return ESP_OK;
}

bool sticky_touch_is_tracking(void)
{
    return s_tracking;
}

sticky_touch_evt_t sticky_touch_poll(bool landscape_mode)
{
    s_landscape = landscape_mode;
    sticky_touch_evt_t evt = {TOUCH_EVT_NONE, 0, 0};
    if (s_evt_queue) {
        xQueueReceive(s_evt_queue, &evt, 0);
    }
    return evt;
}

static void stop_sampler(void)
{
    if (!s_sampler_task) return;
    s_stop_waiter = xTaskGetCurrentTaskHandle();
    s_sampler_run = false;
    xTaskNotifyGive(s_sampler_task);
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(SAMPLER_STOP_TMO_MS)) == 0) {
        ESP_LOGW(TAG, "Touch sampler did not stop in time");
    }
    s_stop_waiter = NULL;
}

void sticky_touch_power_down(void)
{
    /* Stop the sampler first: it re-arms the level interrupt after every report, so detaching
     * the handler while it still runs could re-enable a low-level IRQ that has no handler. */
    stop_sampler();
    if (s_irq_attached) {
        gpio_intr_disable(BSP_PIN_TOUCH_INT);
        gpio_wakeup_disable(BSP_PIN_TOUCH_INT);
        gpio_isr_handler_remove(BSP_PIN_TOUCH_INT);
        s_irq_attached = false;
    }
    s_tracking = false;
    if (s_evt_queue) xQueueReset(s_evt_queue);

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
