#include "sticky_power.h"

#include <stdio.h>

#include "bsp_pins.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "sticky_power";

/* Power control & sensor wake pins from devices/reterminal-sticky/AGENTS.md; GPIO39 charger EN left untouched. */
#define STICKY_PIN_PWR_HOLD  45
#define STICKY_PIN_PWR_LOCK  46
#define STICKY_PIN_EXT_PWR   9
#define STICKY_PIN_IMU_INT   7

#define KEY_AI_HOLD_MS       2000U

typedef struct {
    int pin;
    bool prev_down;
    bool long_fired;
    uint32_t down_ms;
} key_state_t;

static key_state_t s_keys[3] = {
    {.pin = BSP_PIN_KEY_AI},
    {.pin = BSP_PIN_KEY_UP},
    {.pin = BSP_PIN_KEY_DOWN},
};

static TaskHandle_t s_key_notify_task;
static uint32_t s_key_notify_bit;
static bool s_key_irq_attached;

static void IRAM_ATTR key_gpio_isr(void *arg)
{
    (void)arg;
    TaskHandle_t task = s_key_notify_task;
    uint32_t bit = s_key_notify_bit;
    if (task && bit) {
        BaseType_t hpw = pdFALSE;
        xTaskNotifyFromISR(task, bit, eSetBits, &hpw);
        if (hpw) portYIELD_FROM_ISR();
    }
}

esp_err_t sticky_power_init(void)
{
    /* Release deep sleep holds after ensuring power latch outputs stay HIGH. */
    const gpio_config_t pwr_out = {
        .pin_bit_mask = (1ULL << STICKY_PIN_PWR_HOLD) | (1ULL << STICKY_PIN_PWR_LOCK),
        .mode = GPIO_MODE_OUTPUT,
    };
    esp_err_t err = gpio_config(&pwr_out);
    if (err == ESP_OK) err = gpio_set_level(STICKY_PIN_PWR_HOLD, 1);
    if (err == ESP_OK) err = gpio_set_level(STICKY_PIN_PWR_LOCK, 1);
    if (err != ESP_OK) return err;

    gpio_deep_sleep_hold_dis();
    gpio_hold_dis(STICKY_PIN_PWR_HOLD);
    gpio_hold_dis(STICKY_PIN_PWR_LOCK);
    gpio_hold_dis(BSP_PIN_CHARGER_EN);
    gpio_hold_dis(BSP_PIN_EPD_EN);
    gpio_hold_dis(BSP_PIN_TOUCH_PWR);
    gpio_hold_dis(BSP_PIN_PDM_EN);
    gpio_hold_dis(BSP_PIN_SD_PWR);

    /* Enable BQ25616 charging (active-LOW EN_BAT_CHGn per Seeed sticky_charger reference) and keep OFF unused rails. */
    const gpio_config_t rail_outs = {
        .pin_bit_mask = (1ULL << BSP_PIN_CHARGER_EN) | (1ULL << BSP_PIN_PDM_EN) | (1ULL << BSP_PIN_SD_PWR),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&rail_outs);
    gpio_set_level(BSP_PIN_CHARGER_EN, 0);
    gpio_set_level(BSP_PIN_PDM_EN, 0);
    gpio_set_level(BSP_PIN_SD_PWR, 0);

    const gpio_config_t ext_in = {
        .pin_bit_mask = (1ULL << STICKY_PIN_EXT_PWR),
        .mode = GPIO_MODE_INPUT,
    };
    err = gpio_config(&ext_in);
    if (err != ESP_OK) return err;

    /* Deisolate RTC wakeup GPIOs if waking from Deep Sleep before reconfiguring keys. */
    if (rtc_gpio_is_valid_gpio(BSP_PIN_KEY_AI)) {
        rtc_gpio_deinit(BSP_PIN_KEY_AI);
    }
    if (rtc_gpio_is_valid_gpio(STICKY_PIN_IMU_INT)) {
        rtc_gpio_deinit(STICKY_PIN_IMU_INT);
    }

    const gpio_config_t keys_in = {
        .pin_bit_mask = (1ULL << BSP_PIN_KEY_AI) | (1ULL << BSP_PIN_KEY_UP) | (1ULL << BSP_PIN_KEY_DOWN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    err = gpio_config(&keys_in);
    if (err != ESP_OK) return err;

    /* Preserve power latches, charger enable, unused rail gating, and key inputs across Automatic Light-Sleep. */
    gpio_sleep_sel_dis(STICKY_PIN_PWR_HOLD);
    gpio_sleep_sel_dis(STICKY_PIN_PWR_LOCK);
    gpio_sleep_sel_dis(BSP_PIN_CHARGER_EN);
    gpio_sleep_sel_dis(BSP_PIN_PDM_EN);
    gpio_sleep_sel_dis(BSP_PIN_SD_PWR);
    gpio_sleep_sel_dis(BSP_PIN_KEY_AI);
    gpio_sleep_sel_dis(BSP_PIN_KEY_UP);
    gpio_sleep_sel_dis(BSP_PIN_KEY_DOWN);
    return ESP_OK;
}

esp_err_t sticky_power_register_key_notify(TaskHandle_t notify_task, uint32_t notify_bit)
{
    s_key_notify_task = notify_task;
    s_key_notify_bit = notify_bit;

    if (!s_key_irq_attached) {
        for (int i = 0; i < 3; i++) {
            gpio_set_intr_type(s_keys[i].pin, GPIO_INTR_ANYEDGE);
            gpio_isr_handler_add(s_keys[i].pin, key_gpio_isr, NULL);
        }
        s_key_irq_attached = true;
    }
    return ESP_OK;
}

bool sticky_ext_power_present(void)
{
    return gpio_get_level(STICKY_PIN_EXT_PWR) == 1;
}

bool sticky_key_up_held_at_boot(void)
{
    return gpio_get_level(BSP_PIN_KEY_UP) == 0;
}

bool sticky_keys_any_down(void)
{
    for (int i = 0; i < 3; i++) {
        if (s_keys[i].prev_down || gpio_get_level(s_keys[i].pin) == 0) {
            return true;
        }
    }
    return false;
}

sticky_key_event_t sticky_keys_poll(uint32_t dt_ms)
{
    static uint32_t combo_ms;
    static bool combo_fired;

    bool up_down = (gpio_get_level(BSP_PIN_KEY_UP) == 0) && (gpio_get_level(BSP_PIN_KEY_DOWN) == 0);
    if (up_down) {
        combo_ms += dt_ms;
        if (!combo_fired && combo_ms >= KEY_AI_HOLD_MS) {
            combo_fired = true;
            s_keys[1].long_fired = true;
            s_keys[2].long_fired = true;
            return KEY_EVT_UP_DOWN_HOLD_2S;
        }
    } else {
        combo_ms = 0;
        combo_fired = false;
    }

    sticky_key_event_t evt = KEY_EVT_NONE;
    for (int i = 0; i < 3; i++) {
        bool down = (gpio_get_level(s_keys[i].pin) == 0);
        if (down) {
            s_keys[i].down_ms += dt_ms;
            if (i == 0 && !s_keys[i].long_fired && s_keys[i].down_ms >= KEY_AI_HOLD_MS) {
                s_keys[i].long_fired = true;
                evt = KEY_EVT_AI_LONG_2S;
            }
        } else if (s_keys[i].prev_down) {
            if (!s_keys[i].long_fired && s_keys[i].down_ms >= 30) {
                if (i == 0) evt = KEY_EVT_AI_SHORT;
                else if (i == 1) evt = KEY_EVT_UP_SHORT;
                else if (i == 2) evt = KEY_EVT_DOWN_SHORT;
            }
            s_keys[i].down_ms = 0;
            s_keys[i].long_fired = false;
        } else {
            s_keys[i].down_ms = 0;
            s_keys[i].long_fired = false;
        }
        s_keys[i].prev_down = down;
    }
    return evt;
}

void sticky_enter_deep_sleep(bool enable_imu_wake)
{
    /* Wait until AI button (GPIO4) is released so EXT1 low-level wake does not fire immediately. */
    while (gpio_get_level(BSP_PIN_KEY_AI) == 0) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    vTaskDelay(pdMS_TO_TICKS(100));

    if (s_key_irq_attached) {
        for (int i = 0; i < 3; i++) {
            gpio_isr_handler_remove(s_keys[i].pin);
        }
        s_key_irq_attached = false;
    }

    /* Hold power latches HIGH, charger enabled LOW, and peripheral enables LOW across deep sleep. */
    gpio_set_level(BSP_PIN_CHARGER_EN, 0);
    gpio_set_level(BSP_PIN_EPD_EN, 0);
    gpio_set_level(BSP_PIN_TOUCH_PWR, 0);
    gpio_set_level(BSP_PIN_PDM_EN, 0);
    gpio_set_level(BSP_PIN_SD_PWR, 0);
    gpio_set_level(STICKY_PIN_PWR_HOLD, 1);
    gpio_set_level(STICKY_PIN_PWR_LOCK, 1);

    gpio_hold_en(BSP_PIN_CHARGER_EN);
    gpio_hold_en(BSP_PIN_EPD_EN);
    gpio_hold_en(BSP_PIN_TOUCH_PWR);
    gpio_hold_en(BSP_PIN_PDM_EN);
    gpio_hold_en(BSP_PIN_SD_PWR);
    gpio_hold_en(STICKY_PIN_PWR_HOLD);
    gpio_hold_en(STICKY_PIN_PWR_LOCK);
    gpio_deep_sleep_hold_en();

    uint64_t ext1_mask = (1ULL << BSP_PIN_KEY_AI);
    if (rtc_gpio_is_valid_gpio(BSP_PIN_KEY_AI)) {
        rtc_gpio_pullup_en(BSP_PIN_KEY_AI);
        rtc_gpio_pulldown_dis(BSP_PIN_KEY_AI);
    }
    if (enable_imu_wake && rtc_gpio_is_valid_gpio(STICKY_PIN_IMU_INT)) {
        ext1_mask |= (1ULL << STICKY_PIN_IMU_INT);
        rtc_gpio_pullup_en(STICKY_PIN_IMU_INT);
        rtc_gpio_pulldown_dis(STICKY_PIN_IMU_INT);
    }

    ESP_ERROR_CHECK(esp_sleep_enable_ext1_wakeup_io(ext1_mask, ESP_EXT1_WAKEUP_ANY_LOW));
    ESP_LOGI(TAG, "Entering deep sleep (ext1_mask=0x%llx, imu_wake=%d)",
             (unsigned long long)ext1_mask, (int)enable_imu_wake);
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(30));
    /* Automatic light sleep leaves its timer wakeup armed, which would end deep sleep at once. Disarm it
     * after the last blocking call, because every idle period arms it again. */
    (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    esp_deep_sleep_start();
}
