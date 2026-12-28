#include "pico_power.h"

#include "bsp_epd.h"
#include "cst836u.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_attr.h"
#include "esp_log.h"
#if CONFIG_PM_ENABLE
#include "esp_pm.h"
#endif
#include "esp_private/sleep_cpu.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pico_input.h"
#include "pico_power_policy.h"
#include "pico_wifi.h"
#include "read_pico_board.h"
#include "read_pico_pmu.h"
#include "sc7a20h.h"
#include "sc7a20h_lab.h"
#include "sdkconfig.h"

static const char *TAG = "pico_power";
#define SLEEP_MAX_ATTEMPTS 6

static TaskHandle_t s_pmu_notify_task;
static uint32_t s_pmu_notify_bit;
static bool s_ioe_irq_attached;
static volatile bool s_ioe_irq_pending;
#if CONFIG_PM_ENABLE && PAPERCRATE_PICO_ENABLE_AUTO_LIGHT_SLEEP
static esp_pm_lock_handle_t s_usb_no_ls_lock;
static bool s_usb_no_ls_held;
#endif

static void IRAM_ATTR ioe_int_isr(void *arg)
{
    (void)arg;
    s_ioe_irq_pending = true;
    BaseType_t hpw = pdFALSE;
    if (s_pmu_notify_task && s_pmu_notify_bit) {
        xTaskNotifyFromISR(s_pmu_notify_task, s_pmu_notify_bit, eSetBits, &hpw);
        if (hpw) {
            portYIELD_FROM_ISR();
        }
    }
}

static esp_err_t ioe_irq_attach(void)
{
    if (!s_pmu_notify_task || !s_pmu_notify_bit) return ESP_OK;
    if (s_ioe_irq_attached) return ESP_OK;

    gpio_num_t pin = (gpio_num_t)READ_PICO_IOE_INT_GPIO;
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

    err = gpio_isr_handler_add(pin, ioe_int_isr, NULL);
    if (err == ESP_ERR_INVALID_STATE) {
        esp_err_t svc_err = gpio_install_isr_service(0);
        if (svc_err == ESP_OK || svc_err == ESP_ERR_INVALID_STATE) {
            err = gpio_isr_handler_add(pin, ioe_int_isr, NULL);
        } else {
            err = svc_err;
        }
    }
    if (err == ESP_OK) {
        s_ioe_irq_attached = true;
    }
    return err;
}

void pico_power_set_ext_power(bool ext_power)
{
#if CONFIG_PM_ENABLE && PAPERCRATE_PICO_ENABLE_AUTO_LIGHT_SLEEP
    if (!s_usb_no_ls_lock) return;
    bool usb_conn = usb_serial_jtag_is_connected();
    bool keep_awake = ext_power || usb_conn;
    if (keep_awake && !s_usb_no_ls_held) {
        if (esp_pm_lock_acquire(s_usb_no_ls_lock) == ESP_OK) {
            s_usb_no_ls_held = true;
            ESP_LOGI(TAG, "Auto light sleep -> PAUSED (ext_power=%d usb=%d)", ext_power, usb_conn);
        }
    } else if (!keep_awake && s_usb_no_ls_held) {
        if (esp_pm_lock_release(s_usb_no_ls_lock) == ESP_OK) {
            s_usb_no_ls_held = false;
            ESP_LOGI(TAG, "Auto light sleep -> ENABLED (ext_power=%d usb=%d)", ext_power, usb_conn);
        }
    }
#else
    (void)ext_power;
#endif
}

static void ioe_irq_detach(void)
{
    if (!s_ioe_irq_attached) return;
    gpio_num_t pin = (gpio_num_t)READ_PICO_IOE_INT_GPIO;
    gpio_isr_handler_remove(pin);
    gpio_set_intr_type(pin, GPIO_INTR_DISABLE);
    s_ioe_irq_attached = false;
}

esp_err_t pico_power_init(read_pico_handle_t *hw)
{
    if (hw && hw->pmu_ready) {
        read_pico_pmu_drain_events();
    }
    esp_err_t err = sleep_cpu_configure(true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "sleep_cpu_configure(true) skipped: %s", esp_err_to_name(err));
    }

    gpio_sleep_sel_dis((gpio_num_t)CONFIG_READ_PICO_I2C_SDA_GPIO);
    gpio_sleep_sel_dis((gpio_num_t)CONFIG_READ_PICO_I2C_SCL_GPIO);
    gpio_sleep_sel_dis((gpio_num_t)READ_PICO_IOE_INT_GPIO);
    if (hw && hw->sensor) {
        gpio_num_t acc_int = sc7a20h_int1_gpio(hw->sensor);
        if (acc_int != GPIO_NUM_NC) {
            gpio_sleep_sel_dis(acc_int);
        }
    }

#if CONFIG_PM_ENABLE && PAPERCRATE_PICO_ENABLE_AUTO_LIGHT_SLEEP
    if (!s_usb_no_ls_lock) {
        (void)esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "usb_no_ls", &s_usb_no_ls_lock);
    }
    bool init_ext = false;
    if (hw && hw->pmu_ready) {
        const pmu_snapshot_t *snap = read_pico_pmu_get();
        if (snap && snap->status_ok) {
            init_ext = (snap->charge_state == PMU_CHARGE_CHARGING ||
                        snap->charge_state == PMU_CHARGE_FULL_INFERRED ||
                        (snap->flags & PMU_STATUS_CHARGING_ACTIVE) != 0);
        }
    }
    pico_power_set_ext_power(init_ext);

    esp_pm_config_t pm_cfg = {
        .max_freq_mhz = 240,
        .min_freq_mhz = 80,
        .light_sleep_enable = true,
    };
    err = esp_pm_configure(&pm_cfg);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "PM enabled: DFS %d..%d MHz + auto light sleep",
                 pm_cfg.min_freq_mhz, pm_cfg.max_freq_mhz);
    } else {
        ESP_LOGW(TAG, "esp_pm_configure failed: %s", esp_err_to_name(err));
    }
#endif
    return ESP_OK;
}

esp_err_t pico_power_irq_init(TaskHandle_t notify_task, uint32_t pmu_notify_bit)
{
    s_pmu_notify_task = notify_task;
    s_pmu_notify_bit = pmu_notify_bit;
    s_ioe_irq_pending = (gpio_get_level((gpio_num_t)READ_PICO_IOE_INT_GPIO) == 0);
    return ioe_irq_attach();
}

bool pico_power_ioe_irq_pending(void)
{
    bool pending = s_ioe_irq_pending || (gpio_get_level((gpio_num_t)READ_PICO_IOE_INT_GPIO) == 0);
    s_ioe_irq_pending = false;
    return pending;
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

pico_wake_reason_t pico_power_enter_light_sleep(read_pico_handle_t *hw, bool enable_pickup_wake)
{
    if (!hw || !hw->pmu_ready) {
        ESP_LOGW(TAG, "Skipping light sleep: PMU power-key wake unavailable");
        return PICO_WAKE_NONE;
    }

    ESP_LOGI(TAG, "Entering Read Pico light sleep (pickup_wake=%d, Mac playback NOT paused)",
             enable_pickup_wake);

    ioe_irq_detach();
    pico_input_irq_suspend();

    bsp_epd_poweroff_rails();
    pico_wifi_stop();

    wait_key_release_idle(800);

    esp_err_t err = read_pico_ioe_sleep(false);
    if (hw->touch && cst836u_get_mode(hw->touch) != CST836U_MODE_DEEPSLEEP) {
        esp_err_t touch_err = cst836u_set_mode(hw->touch, CST836U_MODE_DEEPSLEEP);
        if (err == ESP_OK) err = touch_err;
    }

    bool acc_was_on = hw->sensor && sc7a20h_powered(hw->sensor);
    bool pickup_armed = false;
    gpio_num_t acc_int_gpio = hw->sensor ? sc7a20h_int1_gpio(hw->sensor) : GPIO_NUM_NC;
    if (enable_pickup_wake && hw->sensor) {
        if (sc7a20h_arm_pickup_wake(hw->sensor, NULL) == ESP_OK &&
            sc7a20h_config_light_sleep_wakeup(hw->sensor) == ESP_OK) {
            if (acc_int_gpio != GPIO_NUM_NC) {
                gpio_sleep_sel_dis(acc_int_gpio);
            }
            pickup_armed = true;
        } else {
            ESP_LOGW(TAG, "Failed to arm SC7A20H pickup wake; powering down accelerometer");
            (void)sc7a20h_power_down(hw->sensor);
        }
    } else if (acc_was_on) {
        (void)sc7a20h_power_down(hw->sensor);
    }

    gpio_sleep_sel_dis((gpio_num_t)READ_PICO_IOE_INT_GPIO);
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << READ_PICO_IOE_INT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (err == ESP_OK) {
        err = gpio_config(&io);
    }
    if (err == ESP_OK) {
        err = gpio_wakeup_enable((gpio_num_t)READ_PICO_IOE_INT_GPIO, GPIO_INTR_LOW_LEVEL);
    }
    if (err == ESP_OK) {
        err = esp_sleep_enable_gpio_wakeup();
    }
    pico_wake_reason_t reason = PICO_WAKE_NONE;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Cannot configure power-key wake: %s", esp_err_to_name(err));
    }
    for (unsigned attempt = 0; err == ESP_OK && attempt < SLEEP_MAX_ATTEMPTS; ++attempt) {
        read_pico_clear_ioe_int();
        esp_err_t sleep_err = ESP_ERR_SLEEP_REJECT;
        if (gpio_get_level((gpio_num_t)READ_PICO_IOE_INT_GPIO) != 0) {
            /* esp_pm auto light sleep leaves its timer wake source armed (0 us after esp_pm_configure()),
             * which makes a manual sleep fail as "too short" or end early. It re-arms the timer itself. */
            (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
            sleep_err = esp_light_sleep_start();
        }
        if (sleep_err != ESP_OK && sleep_err != ESP_ERR_SLEEP_REJECT) {
            ESP_LOGW(TAG, "Light sleep failed: %s", esp_err_to_name(sleep_err));
            break;
        }

        int int1_lvl = pickup_armed ? sc7a20h_int1_level(hw->sensor) : 0;
        read_pico_clear_ioe_int();
        if (read_pico_pmu_take_key_wakeup()) {
            reason = PICO_WAKE_POWER_KEY;
            break;
        }
        if (pickup_armed) {
            sc7a20h_aoi_src_t aoi = {0};
            if (int1_lvl > 0 || (sc7a20h_aoi_read(hw->sensor, SC7A20H_AOI1, &aoi) == ESP_OK && aoi.ia)) {
                (void)sc7a20h_ack_int(hw->sensor);
                reason = PICO_WAKE_PICKUP;
                break;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
    (void)gpio_wakeup_disable((gpio_num_t)READ_PICO_IOE_INT_GPIO);
    if (enable_pickup_wake && acc_int_gpio != GPIO_NUM_NC) {
        (void)gpio_wakeup_disable(acc_int_gpio);
        (void)sc7a20h_int_route(hw->sensor, 0);
        (void)sc7a20h_ack_int(hw->sensor);
    }

    (void)read_pico_ioe_wake();
    if (hw->touch && cst836u_get_mode(hw->touch) == CST836U_MODE_DEEPSLEEP) {
        (void)cst836u_wake(hw->touch);
    }
    if (acc_was_on && hw->sensor) {
        (void)sc7a20h_power_up(hw->sensor);
    } else if (pickup_armed && hw->sensor) {
        (void)sc7a20h_power_down(hw->sensor);
    }
    /* KEY_DOWN already woke us; the KEY_SHORT of the same press only arrives on release. Drain until the
     * key is up, or the main loop would take it as a new sleep request. A hold past 1.5 s is KEY_LONG. */
    wait_key_release_idle(2000);

    s_ioe_irq_pending = false;
    (void)ioe_irq_attach();
    pico_input_irq_resume();

    if (reason == PICO_WAKE_NONE) {
        ESP_LOGW(TAG, "Light sleep ended without a valid key or pickup event; restoring peripherals");
    } else {
        ESP_LOGI(TAG, "Woke from Read Pico light sleep via %s",
                 reason == PICO_WAKE_PICKUP ? "pickup" : "power key");
    }
    return reason;
}
