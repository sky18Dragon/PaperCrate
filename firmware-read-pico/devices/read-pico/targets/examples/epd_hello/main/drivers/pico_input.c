#include "pico_input.h"

#include <stdlib.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_board.h"

#define PICO_KEY_AREA_TOP       1300
#define PICO_KEY_PITCH          160
#define PICO_KEY_COUNT          3
#define PICO_KEY_LONG_MS        1500U

#define SWIPE_MIN_PX            70
#define TAP_MAX_TRAVEL_PX       25
#define TAP_MAX_HOLD_MS         500U

static bool s_touch_active;
static bool s_multi_cancelled;
static bool s_is_bezel_key;
static int s_bezel_key_idx = -1;
static bool s_bezel_long_fired;
static uint32_t s_hold_ms;
static int s_start_x;
static int s_start_y;
static int s_last_x;
static int s_last_y;

static TaskHandle_t s_notify_task;
static uint32_t s_notify_bit;
static bool s_irq_attached;

static void IRAM_ATTR tp_int_isr(void *arg)
{
    (void)arg;
    BaseType_t hpw = pdFALSE;
    if (s_notify_task && s_notify_bit) {
        xTaskNotifyFromISR(s_notify_task, s_notify_bit, eSetBits, &hpw);
        if (hpw) {
            portYIELD_FROM_ISR();
        }
    }
}

static esp_err_t tp_irq_attach(void)
{
    if (!s_notify_task || !s_notify_bit) return ESP_OK;
    if (s_irq_attached) return ESP_OK;

    gpio_num_t pin = (gpio_num_t)READ_PICO_TP_INT_GPIO;
    gpio_sleep_sel_dis(pin);
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) return err;

    err = gpio_isr_handler_add(pin, tp_int_isr, NULL);
    if (err == ESP_ERR_INVALID_STATE) {
        esp_err_t svc_err = gpio_install_isr_service(0);
        if (svc_err == ESP_OK || svc_err == ESP_ERR_INVALID_STATE) {
            err = gpio_isr_handler_add(pin, tp_int_isr, NULL);
        } else {
            err = svc_err;
        }
    }
    if (err == ESP_OK) {
        s_irq_attached = true;
    }
    return err;
}

esp_err_t pico_input_irq_init(TaskHandle_t notify_task, uint32_t notify_bit)
{
    s_notify_task = notify_task;
    s_notify_bit = notify_bit;
    return tp_irq_attach();
}

void pico_input_irq_suspend(void)
{
    if (!s_irq_attached) return;
    gpio_num_t pin = (gpio_num_t)READ_PICO_TP_INT_GPIO;
    gpio_isr_handler_remove(pin);
    gpio_set_intr_type(pin, GPIO_INTR_DISABLE);
    s_irq_attached = false;
}

void pico_input_irq_resume(void)
{
    (void)tp_irq_attach();
}

bool pico_input_is_active(void)
{
    return s_touch_active;
}

static int hit_bezel_key(uint16_t x, uint16_t y)
{
    if (y < PICO_KEY_AREA_TOP) return -1;
    int idx = (int)(x / PICO_KEY_PITCH);
    if (idx < 0 || idx >= PICO_KEY_COUNT) return -1;
    return idx;
}

bool pico_input_key2_held_at_boot(cst836u_handle_t tp)
{
    if (!tp) return false;
    int hits = 0;
    for (int i = 0; i < 6; i++) {
        cst836u_touch_t t = {0};
        if (cst836u_read(tp, &t) == ESP_OK && t.touched && t.count == 1) {
            if (hit_bezel_key(t.x, t.y) == 1) {
                hits++;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    return hits >= 3;
}

static void reset_touch_state(void)
{
    s_touch_active = false;
    s_multi_cancelled = false;
    s_is_bezel_key = false;
    s_bezel_key_idx = -1;
    s_bezel_long_fired = false;
    s_hold_ms = 0;
}

pico_input_event_t pico_input_poll(cst836u_handle_t tp, bool landscape, bool landscape_flip_180, uint32_t dt_ms)
{
    if (!tp) return PICO_INPUT_NONE;

    cst836u_touch_t t = {0};
    if (cst836u_read(tp, &t) != ESP_OK) {
        return PICO_INPUT_NONE;
    }

    if (t.touched && t.count > 0) {
        if (t.count > 1) {
            /* Cancel any gesture or bezel hold cleanly on multi-touch */
            s_touch_active = true;
            s_multi_cancelled = true;
            return PICO_INPUT_NONE;
        }
        if (s_multi_cancelled) {
            return PICO_INPUT_NONE;
        }

        if (!s_touch_active) {
            s_touch_active = true;
            s_hold_ms = dt_ms;
            s_bezel_long_fired = false;
            int k = hit_bezel_key(t.x, t.y);
            if (k >= 0) {
                s_is_bezel_key = true;
                s_bezel_key_idx = k;
            } else {
                s_is_bezel_key = false;
                s_bezel_key_idx = -1;
                s_start_x = s_last_x = (int)t.x;
                s_start_y = s_last_y = (int)t.y;
            }
        } else {
            s_hold_ms += dt_ms;
            if (!s_is_bezel_key) {
                s_last_x = (int)t.x;
                s_last_y = (int)t.y;
            } else if (s_bezel_key_idx == 1 && !s_bezel_long_fired && s_hold_ms >= PICO_KEY_LONG_MS) {
                s_bezel_long_fired = true;
                return PICO_INPUT_KEY2_LONG;
            }
        }
        return PICO_INPUT_NONE;
    }

    if (!s_touch_active) {
        return PICO_INPUT_NONE;
    }

    /* Finger lifted */
    if (s_multi_cancelled) {
        reset_touch_state();
        return PICO_INPUT_NONE;
    }

    pico_input_event_t evt = PICO_INPUT_NONE;
    if (s_is_bezel_key) {
        if (!s_bezel_long_fired) {
            if (s_bezel_key_idx == 0) evt = PICO_INPUT_KEY1_SHORT;
            else if (s_bezel_key_idx == 1) evt = PICO_INPUT_KEY2_SHORT;
            else if (s_bezel_key_idx == 2) evt = PICO_INPUT_KEY3_SHORT;
        }
    } else {
        int dx = s_last_x - s_start_x;
        int dy = s_last_y - s_start_y;
        int adx = abs(dx);
        int ady = abs(dy);

        /* 90 deg CCW landscape (flip=false) maps horizontal X along +dy;
         * 90 deg CW landscape (flip=true, USB-C on top) maps horizontal X along -dy. */
        int horiz = landscape ? (landscape_flip_180 ? -dy : dy) : dx;
        int a_horiz = abs(horiz);
        int a_perp = landscape ? adx : ady;

        if (a_horiz >= SWIPE_MIN_PX && (a_horiz * 5) > (a_perp * 6)) {
            evt = (horiz < 0) ? PICO_INPUT_SWIPE_LEFT : PICO_INPUT_SWIPE_RIGHT;
        } else if (adx < TAP_MAX_TRAVEL_PX && ady < TAP_MAX_TRAVEL_PX && s_hold_ms < TAP_MAX_HOLD_MS) {
            evt = PICO_INPUT_TAP;
        }
    }

    reset_touch_state();
    return evt;
}
