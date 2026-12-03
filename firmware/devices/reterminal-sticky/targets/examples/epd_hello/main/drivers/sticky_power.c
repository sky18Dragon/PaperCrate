#include "sticky_power.h"

#include "bsp_pins.h"
#include "driver/gpio.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Power control pins from devices/reterminal-sticky/AGENTS.md; GPIO39 charger EN left untouched. */
#define STICKY_PIN_PWR_HOLD  45
#define STICKY_PIN_PWR_LOCK  46
#define STICKY_PIN_EXT_PWR   9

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

esp_err_t sticky_power_init(void)
{
    const gpio_config_t pwr_out = {
        .pin_bit_mask = (1ULL << STICKY_PIN_PWR_HOLD) | (1ULL << STICKY_PIN_PWR_LOCK),
        .mode = GPIO_MODE_OUTPUT,
    };
    esp_err_t err = gpio_config(&pwr_out);
    if (err == ESP_OK) err = gpio_set_level(STICKY_PIN_PWR_HOLD, 1);
    if (err == ESP_OK) err = gpio_set_level(STICKY_PIN_PWR_LOCK, 1);
    if (err != ESP_OK) return err;

    const gpio_config_t ext_in = {
        .pin_bit_mask = (1ULL << STICKY_PIN_EXT_PWR),
        .mode = GPIO_MODE_INPUT,
    };
    err = gpio_config(&ext_in);
    if (err != ESP_OK) return err;

    const gpio_config_t keys_in = {
        .pin_bit_mask = (1ULL << BSP_PIN_KEY_AI) | (1ULL << BSP_PIN_KEY_UP) | (1ULL << BSP_PIN_KEY_DOWN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    return gpio_config(&keys_in);
}

bool sticky_ext_power_present(void)
{
    return gpio_get_level(STICKY_PIN_EXT_PWR) == 1;
}

bool sticky_key_up_held_at_boot(void)
{
    return gpio_get_level(BSP_PIN_KEY_UP) == 0;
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

void sticky_enter_deep_sleep(void)
{
    /* Wait until AI button (GPIO4) is released so EXT1 low-level wake does not fire immediately. */
    while (gpio_get_level(BSP_PIN_KEY_AI) == 0) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    vTaskDelay(pdMS_TO_TICKS(100));

    ESP_ERROR_CHECK(esp_sleep_enable_ext1_wakeup_io(1ULL << BSP_PIN_KEY_AI, ESP_EXT1_WAKEUP_ANY_LOW));
    esp_deep_sleep_start();
}
