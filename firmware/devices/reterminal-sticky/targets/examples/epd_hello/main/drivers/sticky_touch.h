/*
 * GT911 capacitive touch driver on I2C0 (SDA=3, SCL=2, PWR=42, RST=41, INT=21).
 * GPIO21 low-level interrupt (also the light-sleep wake source) wakes a dedicated sampler task (50 Hz while touched) that queues gestures,
 * so swipes are not lost while the main loop blocks on HTTP or e-paper refreshes.
 * Swipe threshold: |d_major| >= 80 px and |d_major| > 2 * |d_minor| (120 px rejected short flicks).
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
    TOUCH_EVT_NONE = 0,
    TOUCH_EVT_TAP,
    TOUCH_EVT_SWIPE_LEFT,
    TOUCH_EVT_SWIPE_RIGHT,
} sticky_touch_event_t;

typedef struct {
    sticky_touch_event_t type;
    int16_t x; /* touch-down point in the portrait UI frame (480x800, origin top-left) */
    int16_t y;
} sticky_touch_evt_t;

esp_err_t sticky_touch_init(void);
esp_err_t sticky_touch_register_notify(TaskHandle_t notify_task, uint32_t notify_bit);
/* Pop one queued gesture (non-blocking; type NONE when empty); landscape_mode selects the swipe axis
 * for upcoming releases. Tap coordinates are always reported in the portrait UI frame. */
sticky_touch_evt_t sticky_touch_poll(bool landscape_mode);

bool sticky_touch_is_tracking(void);
void sticky_touch_power_down(void);

#ifdef __cplusplus
}
#endif
