#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cst836u.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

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

typedef struct {
    pico_input_event_t type;
    int16_t x; /* touch-down point for PICO_INPUT_TAP, raw CST836U frame (= 684x1216 portrait UI) */
    int16_t y;
    int64_t t_us; /* esp_timer time the gesture was recognised */
} pico_input_evt_t;

/* Sample CST836U at boot (~150 ms) to check if bezel KEY2 is held. */
bool pico_input_key2_held_at_boot(cst836u_handle_t tp);

/* Start the dedicated CST836U sampler task (woken by the TP_INT edge ISR) that turns touch and
 * bezel keys into queued events; `notify_bit` wakes the main task on touch-down and on events. */
esp_err_t pico_input_start(cst836u_handle_t tp, TaskHandle_t notify_task, uint32_t notify_bit);

/* Pop one queued event (non-blocking; type NONE when empty); the orientation applies to gestures
 * released from now on. */
pico_input_evt_t pico_input_poll(bool landscape, bool landscape_flip_180);

/* Pause sampling (waits for an in-flight I2C read) before the CST836U enters deep sleep. */
void pico_input_irq_suspend(void);
void pico_input_irq_resume(void);
bool pico_input_is_active(void);

#ifdef __cplusplus
}
#endif
