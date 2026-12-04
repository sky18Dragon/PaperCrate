#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cst836u.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PICO_INPUT_NONE = 0,
    PICO_INPUT_TAP,
    PICO_INPUT_SWIPE_LEFT,
    PICO_INPUT_SWIPE_RIGHT,
    PICO_INPUT_KEY1_SHORT,
    PICO_INPUT_KEY2_SHORT,
    PICO_INPUT_KEY3_SHORT,
    PICO_INPUT_KEY2_LONG,
} pico_input_event_t;

/* Sample CST836U at boot (~150 ms) to check if bezel KEY2 is held. */
bool pico_input_key2_held_at_boot(cst836u_handle_t tp);

/* Poll CST836U touch & capacitive bezel keys every loop tick (`dt_ms`). */
pico_input_event_t pico_input_poll(cst836u_handle_t tp, bool landscape, bool landscape_flip_180, uint32_t dt_ms);

#ifdef __cplusplus
}
#endif
