#include "pico_input.h"

#include <stdlib.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "read_pico_board.h"

static const char *TAG = "pico_input";

#define PICO_KEY_AREA_TOP       1300
#define PICO_KEY_PITCH          160
#define PICO_KEY_COUNT          3
#define PICO_KEY_LONG_MS        1500U

#define SWIPE_MIN_PX            70
#define TAP_MAX_TRAVEL_PX       25
#define TAP_MAX_HOLD_MS         500U

/* Dedicated sampler task: gestures are captured even while the main loop blocks on HTTP
 * (415 KB gray16 fetch) or a GC16 refresh. Hold times come from timestamps, never from
 * summed main-loop deltas, so a stalled loop cannot fake a KEY2 long press. */
#define SAMPLER_TRACK_MS        30U
#define SAMPLER_IDLE_IRQ_MS     250U
#define SAMPLER_IDLE_POLL_MS    50U
#define SAMPLER_STACK_BYTES     3072U
#define SAMPLER_PRIORITY        5
#define EVENT_QUEUE_LEN         8

/* Gesture state: owned by the sampler task only. */
static bool s_multi_cancelled;
static bool s_is_bezel_key;
static int s_bezel_key_idx = -1;
static bool s_bezel_long_fired;
static int64_t s_down_us;
static int s_start_x;
static int s_start_y;
static int s_last_x;
static int s_last_y;

/* Cross-task state. */
static volatile bool s_touch_active;
static volatile bool s_landscape;
static volatile bool s_flip_180;
static volatile bool s_paused;
static volatile bool s_irq_attached;

static cst836u_handle_t s_tp;
static TaskHandle_t s_notify_task;
static uint32_t s_notify_bit;
static TaskHandle_t s_sampler_task;
static QueueHandle_t s_evt_queue;
static SemaphoreHandle_t s_sample_lock;  /* held while one CST836U report is read */

static void IRAM_ATTR tp_int_isr(void *arg)
{
    (void)arg;
    TaskHandle_t task = s_sampler_task;
    if (task) {
        BaseType_t hpw = pdFALSE;
        vTaskNotifyGiveFromISR(task, &hpw);
        if (hpw) {
            portYIELD_FROM_ISR();
        }
    }
}

static esp_err_t tp_irq_attach(void)
{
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

static void tp_irq_detach(void)
{
    if (!s_irq_attached) return;
    gpio_num_t pin = (gpio_num_t)READ_PICO_TP_INT_GPIO;
    gpio_isr_handler_remove(pin);
    gpio_set_intr_type(pin, GPIO_INTR_DISABLE);
    s_irq_attached = false;
}

static int hit_bezel_key(uint16_t x, uint16_t y)
{
    if (y < PICO_KEY_AREA_TOP) return -1;
    int idx = (int)(x / PICO_KEY_PITCH);
    if (idx < 0 || idx >= PICO_KEY_COUNT) return -1;
    return idx;
}

static void reset_touch_state(void)
{
    s_touch_active = false;
    s_multi_cancelled = false;
    s_is_bezel_key = false;
    s_bezel_key_idx = -1;
    s_bezel_long_fired = false;
}

static void emit_at(pico_input_event_t type, int x, int y)
{
    if (type == PICO_INPUT_NONE) return;
    pico_input_evt_t evt = {type, (int16_t)x, (int16_t)y, esp_timer_get_time()};
    if (xQueueSend(s_evt_queue, &evt, 0) != pdTRUE) {
        ESP_LOGD(TAG, "Input event queue full; dropping event %d", (int)type);
    }
    if (s_notify_task && s_notify_bit) {
        xTaskNotify(s_notify_task, s_notify_bit, eSetBits);
    }
}

static void emit(pico_input_event_t type)
{
    emit_at(type, 0, 0);
}

static pico_input_event_t classify_release(uint32_t hold_ms)
{
    if (s_is_bezel_key) {
        if (s_bezel_long_fired) return PICO_INPUT_NONE;
        if (s_bezel_key_idx == 0) return PICO_INPUT_KEY1_SHORT;
        if (s_bezel_key_idx == 1) return PICO_INPUT_KEY2_SHORT;
        if (s_bezel_key_idx == 2) return PICO_INPUT_KEY3_SHORT;
        return PICO_INPUT_NONE;
    }

    bool landscape = s_landscape;
    bool flip_180 = s_flip_180;
    int dx = s_last_x - s_start_x;
    int dy = s_last_y - s_start_y;
    int adx = abs(dx);
    int ady = abs(dy);

    /* 90 deg CCW landscape (flip=false) maps horizontal X along +dy;
     * 90 deg CW landscape (flip=true, USB-C on top) maps horizontal X along -dy. */
    int horiz = landscape ? (flip_180 ? -dy : dy) : dx;
    int a_horiz = abs(horiz);
    int a_perp = landscape ? adx : ady;

    if (a_horiz >= SWIPE_MIN_PX && (a_horiz * 5) > (a_perp * 6)) {
        return (horiz < 0) ? PICO_INPUT_SWIPE_LEFT : PICO_INPUT_SWIPE_RIGHT;
    }
    if (adx < TAP_MAX_TRAVEL_PX && ady < TAP_MAX_TRAVEL_PX && hold_ms < TAP_MAX_HOLD_MS) {
        return PICO_INPUT_TAP;
    }
    return PICO_INPUT_NONE;
}

/* Read one CST836U report and advance the gesture state machine. */
static void sample_once(void)
{
    cst836u_touch_t t = {0};
    if (cst836u_read(s_tp, &t) != ESP_OK) {
        return;
    }
    int64_t now_us = esp_timer_get_time();

    if (t.touched && t.count > 0) {
        if (t.count > 1) {
            /* Cancel any gesture or bezel hold cleanly on multi-touch */
            s_touch_active = true;
            s_multi_cancelled = true;
            return;
        }
        if (s_multi_cancelled) {
            return;
        }

        if (!s_touch_active) {
            s_touch_active = true;
            s_down_us = now_us;
            s_bezel_long_fired = false;
            int k = hit_bezel_key(t.x, t.y);
            s_is_bezel_key = (k >= 0);
            s_bezel_key_idx = k;
            if (!s_is_bezel_key) {
                s_start_x = s_last_x = (int)t.x;
                s_start_y = s_last_y = (int)t.y;
            }
            if (s_notify_task && s_notify_bit) {
                xTaskNotify(s_notify_task, s_notify_bit, eSetBits);  /* mark activity */
            }
        } else if (!s_is_bezel_key) {
            s_last_x = (int)t.x;
            s_last_y = (int)t.y;
        } else if (s_bezel_key_idx == 1 && !s_bezel_long_fired &&
                   (now_us - s_down_us) >= (int64_t)PICO_KEY_LONG_MS * 1000) {
            s_bezel_long_fired = true;
            emit(PICO_INPUT_KEY2_LONG);
        }
        return;
    }

    if (!s_touch_active) {
        return;
    }

    /* Finger lifted */
    pico_input_event_t evt = s_multi_cancelled
        ? PICO_INPUT_NONE
        : classify_release((uint32_t)((now_us - s_down_us) / 1000));
    int tap_x = s_start_x;
    int tap_y = s_start_y;
    reset_touch_state();
    if (evt == PICO_INPUT_TAP) {
        ESP_LOGI(TAG, "Tap at raw (%d, %d)", tap_x, tap_y);  /* touch-frame calibration aid */
    }
    emit_at(evt, tap_x, tap_y);
}

static void touch_sampler_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t wait_ms = s_touch_active ? SAMPLER_TRACK_MS
                         : (s_irq_attached ? SAMPLER_IDLE_IRQ_MS : SAMPLER_IDLE_POLL_MS);
        ulTaskNotifyTake(pdTRUE, s_paused ? portMAX_DELAY : pdMS_TO_TICKS(wait_ms));
        xSemaphoreTake(s_sample_lock, portMAX_DELAY);
        if (!s_paused) {
            sample_once();
        }
        xSemaphoreGive(s_sample_lock);
    }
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

esp_err_t pico_input_start(cst836u_handle_t tp, TaskHandle_t notify_task, uint32_t notify_bit)
{
    if (!tp) return ESP_ERR_INVALID_ARG;
    if (s_sampler_task) return ESP_OK;

    s_tp = tp;
    s_notify_task = notify_task;
    s_notify_bit = notify_bit;

    s_evt_queue = xQueueCreate(EVENT_QUEUE_LEN, sizeof(pico_input_evt_t));
    s_sample_lock = xSemaphoreCreateMutex();
    if (!s_evt_queue || !s_sample_lock) return ESP_ERR_NO_MEM;

    if (xTaskCreate(touch_sampler_task, "pico_touch", SAMPLER_STACK_BYTES, NULL,
                    SAMPLER_PRIORITY, &s_sampler_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = tp_irq_attach();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "TP_INT IRQ unavailable (%s); sampler polls every %u ms",
                 esp_err_to_name(err), (unsigned)SAMPLER_IDLE_POLL_MS);
    }
    ESP_LOGI(TAG, "CST836U sampler task started (irq=%d)", (int)s_irq_attached);
    return ESP_OK;
}

void pico_input_irq_suspend(void)
{
    tp_irq_detach();
    if (!s_sample_lock) return;
    /* Waits for an in-flight I2C read, so the caller can put the CST836U into deep sleep. */
    xSemaphoreTake(s_sample_lock, portMAX_DELAY);
    s_paused = true;
    reset_touch_state();
    if (s_evt_queue) xQueueReset(s_evt_queue);
    xSemaphoreGive(s_sample_lock);
}

void pico_input_irq_resume(void)
{
    if (!s_sampler_task) return;
    (void)tp_irq_attach();
    s_paused = false;
    xTaskNotifyGive(s_sampler_task);
}

pico_input_evt_t pico_input_poll(bool landscape, bool landscape_flip_180)
{
    s_landscape = landscape;
    s_flip_180 = landscape_flip_180;
    pico_input_evt_t evt = {PICO_INPUT_NONE, 0, 0, 0};
    if (s_evt_queue) {
        xQueueReceive(s_evt_queue, &evt, 0);
    }
    return evt;
}

bool pico_input_is_active(void)
{
    return s_touch_active;
}
