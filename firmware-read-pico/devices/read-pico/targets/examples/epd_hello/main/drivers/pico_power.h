#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "read_pico_init.h"

#ifdef __cplusplus
extern "C" {
#endif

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

/* Official Read Pico light-sleep cycle: drops HV rails, stops Wi-Fi,
 * parks IOE/SC7A20H/CST836U, sleeps until power-key wake on IOE_INT (GPIO41),
 * and restores peripherals on return. Caller handles Wi-Fi reconnect & UI redraw. */
void pico_power_enter_light_sleep(read_pico_handle_t *hw);

#ifdef __cplusplus
}
#endif
