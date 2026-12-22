/*
 * reTerminal Sticky power latch, external-power detect, debounced keys, and deep sleep.
 * Sources: devices/reterminal-sticky/AGENTS.md, bsp_pins.h, reference/deep-sleep-wake.md.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    KEY_EVT_NONE = 0,
    KEY_EVT_AI_SHORT,
    KEY_EVT_AI_LONG_2S,
    KEY_EVT_UP_SHORT,
    KEY_EVT_DOWN_SHORT,
    KEY_EVT_UP_DOWN_HOLD_2S,
} sticky_key_event_t;

esp_err_t sticky_power_init(void);
esp_err_t sticky_power_register_key_notify(TaskHandle_t notify_task, uint32_t notify_bit);
bool sticky_ext_power_present(void);
bool sticky_key_up_held_at_boot(void);
bool sticky_keys_any_down(void);
/* Edge-latched, timestamp-based key events; safe to call after a long main-loop stall. */
sticky_key_event_t sticky_keys_poll(void);

/* Ordered deep sleep: waits for GPIO4 release + debounce, holds power rails,
 * and enables EXT1 any-low wake on GPIO4 (plus GPIO7 IMU WoM when enable_imu_wake is true). */
void sticky_enter_deep_sleep(bool enable_imu_wake);

#ifdef __cplusplus
}
#endif
