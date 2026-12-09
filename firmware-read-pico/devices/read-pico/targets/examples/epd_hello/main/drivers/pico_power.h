#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_init.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PICO_WAKE_NONE = 0,
    PICO_WAKE_POWER_KEY,
    PICO_WAKE_PICKUP,
} pico_wake_reason_t;

typedef struct {
    bool valid;
    uint8_t soc_pct;
    uint16_t battery_mv;
    bool ext_power;
    uint8_t charge_state;
} pico_battery_t;

/* Initialize PMU event draining and CPU light-sleep retention. */
esp_err_t pico_power_init(read_pico_handle_t *hw);

/* Read battery voltage/SOC/charge state from CW32L010 PMU.
 * Sets out->valid = false on I2C failure or unknown SOC. */
esp_err_t pico_power_read_battery(read_pico_handle_t *hw, pico_battery_t *out);

/* Poll PMU event queue and return true on power-key short press. */
bool pico_power_poll_sleep_key(read_pico_handle_t *hw);

/* Attach edge ISR on IOE_INT (GPIO41) for PMU key events without 20 Hz polling. */
esp_err_t pico_power_irq_init(TaskHandle_t notify_task, uint32_t pmu_notify_bit);
bool pico_power_ioe_irq_pending(void);

/* Hold ESP_PM_NO_LIGHT_SLEEP while ext_power or USB-Serial/JTAG is active so USB stays alive;
 * release on battery for full Automatic Light Sleep. */
void pico_power_set_ext_power(bool ext_power);

/* Official Read Pico light-sleep cycle: drops HV rails, stops Wi-Fi,
 * parks IOE/CST836U, optionally arms SC7A20H pickup-to-wake (GPIO1 HIGH) alongside
 * power-key wake on IOE_INT (GPIO41 LOW), and restores peripherals on return. */
pico_wake_reason_t pico_power_enter_light_sleep(read_pico_handle_t *hw, bool enable_pickup_wake);

#ifdef __cplusplus
}
#endif
