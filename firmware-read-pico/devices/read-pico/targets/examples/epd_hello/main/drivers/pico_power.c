#include "pico_power.h"

#include "bsp_epd.h"
#include "cst836u.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_private/sleep_cpu.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pico_wifi.h"
#include "read_pico_board.h"
#include "read_pico_pmu.h"
#include "sc7a20h.h"

static const char *TAG = "pico_power";

esp_err_t pico_power_init(read_pico_handle_t *hw)
{
    if (hw && hw->pmu_ready) {
        read_pico_pmu_drain_events();
    }
    esp_err_t err = sleep_cpu_configure(true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "sleep_cpu_configure(true) skipped: %s", esp_err_to_name(err));
    }
    return ESP_OK;
}

esp_err_t pico_power_read_battery(read_pico_handle_t *hw, pico_battery_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    out->valid = false;
    out->soc_pct = 0;
    out->battery_mv = 0;
    out->ext_power = false;
    out->charge_state = PMU_CHARGE_UNKNOWN;

    if (!hw || !hw->pmu_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = read_pico_pmu_poll();
    if (err != ESP_OK) {
        return err;
    }

    const pmu_snapshot_t *snap = read_pico_pmu_get();
    if (!snap || !snap->status_ok) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    out->battery_mv = snap->battery_mv;
    out->charge_state = snap->charge_state;
    out->ext_power = (snap->charge_state == PMU_CHARGE_CHARGING ||
                      snap->charge_state == PMU_CHARGE_FULL_INFERRED ||
                      (snap->flags & PMU_STATUS_CHARGING_ACTIVE) != 0);

    if (snap->soc_permille <= 1000) {
        out->soc_pct = (uint8_t)(snap->soc_permille / 10);
        out->valid = true;
    }
    return ESP_OK;
}

bool pico_power_poll_sleep_key(read_pico_handle_t *hw)
{
    if (!hw || !hw->pmu_ready) return false;
    (void)read_pico_pmu_poll();
    return read_pico_pmu_take_key_short();
}

static void wait_key_release_idle(int timeout_ms)
{
    int64_t start = esp_timer_get_time() / 1000;
    int64_t high_from = 0;
    while ((esp_timer_get_time() / 1000 - start) < timeout_ms) {
        read_pico_pmu_drain_events();
        read_pico_clear_ioe_int();
        bool held = false;
        if (read_pico_pmu_poll() == ESP_OK) {
            held = (read_pico_pmu_get()->key_state & 0x01U) != 0;
        }
        bool int_high = gpio_get_level((gpio_num_t)READ_PICO_IOE_INT_GPIO) != 0;
        if (!held && int_high) {
            int64_t now = esp_timer_get_time() / 1000;
            if (high_from == 0) high_from = now;
            if ((now - high_from) >= 150) return;
        } else {
            high_from = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void pico_power_enter_light_sleep(read_pico_handle_t *hw)
{
    if (!hw) return;

    ESP_LOGI(TAG, "Entering Read Pico light sleep (Mac playback NOT paused)");
    bsp_epd_poweroff_rails();
    pico_wifi_stop();

    if (hw->pmu_ready) {
        wait_key_release_idle(800);
    }

    (void)read_pico_ioe_sleep(false);
    bool acc_was_on = hw->sensor && sc7a20h_powered(hw->sensor);
    if (acc_was_on) {
        (void)sc7a20h_power_down(hw->sensor);
    }
    if (hw->touch && cst836u_get_mode(hw->touch) != CST836U_MODE_DEEPSLEEP) {
        (void)cst836u_set_mode(hw->touch, CST836U_MODE_DEEPSLEEP);
    }

    gpio_config_t io = {
        .pin_bit_mask = 1ULL << READ_PICO_IOE_INT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    read_pico_clear_ioe_int();
    gpio_wakeup_enable((gpio_num_t)READ_PICO_IOE_INT_GPIO, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();

    bool slept = false;
    for (;;) {
        read_pico_clear_ioe_int();
        if (!slept && gpio_get_level((gpio_num_t)READ_PICO_IOE_INT_GPIO) == 0) {
            if (hw->pmu_ready) read_pico_pmu_drain_events();
            read_pico_clear_ioe_int();
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (slept && gpio_get_level((gpio_num_t)READ_PICO_IOE_INT_GPIO) == 0) {
            if (read_pico_pmu_take_key_wakeup()) {
                break;
            }
            read_pico_clear_ioe_int();
            continue;
        }
        esp_light_sleep_start();
        slept = true;
        read_pico_clear_ioe_int();
        if (read_pico_pmu_take_key_wakeup()) {
            break;
        }
    }

    gpio_wakeup_disable((gpio_num_t)READ_PICO_IOE_INT_GPIO);
    (void)read_pico_ioe_wake();
    if (hw->touch && cst836u_get_mode(hw->touch) == CST836U_MODE_DEEPSLEEP) {
        (void)cst836u_wake(hw->touch);
    }
    if (acc_was_on && hw->sensor) {
        (void)sc7a20h_power_up(hw->sensor);
    }
    if (hw->pmu_ready) {
        read_pico_pmu_drain_events();
    }
    ESP_LOGI(TAG, "Woke from Read Pico light sleep via power key");
}
