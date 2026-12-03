/*
 * GT911 capacitive touch driver on I2C0 (SDA=3, SCL=2, PWR=42, RST=41, INT=21).
 * Official swipe threshold: |d_major| >= 120 px and |d_major| > 2 * |d_minor|.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TOUCH_EVT_NONE = 0,
    TOUCH_EVT_TAP,
    TOUCH_EVT_SWIPE_LEFT,
    TOUCH_EVT_SWIPE_RIGHT,
} sticky_touch_event_t;

esp_err_t sticky_touch_init(void);
sticky_touch_event_t sticky_touch_poll(bool landscape_mode);

#ifdef __cplusplus
}
#endif
