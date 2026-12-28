/*
 * PaperCrate pure-C99 power policy for Read Pico (SC7A20H accelerometer-only).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "posture_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef PAPERCRATE_PICO_ENABLE_AUTO_LIGHT_SLEEP
#define PAPERCRATE_PICO_ENABLE_AUTO_LIGHT_SLEEP 1
#endif

#ifndef PAPERCRATE_PICO_ENABLE_AUTO_IDLE_SLEEP
#define PAPERCRATE_PICO_ENABLE_AUTO_IDLE_SLEEP 1
#endif

#define PICO_ACTIVE_WINDOW_MS           10000U
#define PICO_LOOP_ACTIVE_MS             50U
#define PICO_LOOP_IDLE_MS               100U
#define PICO_HEALTH_POLL_ACTIVE_MS      2000U
#define PICO_HEALTH_POLL_PLAYING_MS     5000U
#define PICO_HEALTH_POLL_SHELF_MS       15000U
#define PICO_OFFLINE_BACKOFF_MIN_MS     5000U
#define PICO_OFFLINE_BACKOFF_MAX_MS     30000U
#define PICO_SHELF_IDLE_SLEEP_MS        300000U
#define PICO_ACCEL_MOTION_DELTA_MG      150

/* Posture roles (shared with Sticky): landscape = record shelf, portrait = now playing. */
#define PICO_SHELF_POSTURE              POSTURE_LANDSCAPE
#define PICO_PLAY_POSTURE               POSTURE_PORTRAIT

/* Battery glyph has no percentage label: SoC is reported to the bridge only when the
 * 5-step icon level (20% each) changes, with 2% hysteresis against gauge jitter. */
#define PICO_BATT_LEVELS                5U
#define PICO_BATT_HYSTERESIS_PCT        2

typedef struct {
    uint32_t idle_ms;
    bool has_prev_accel;
    int16_t prev_ax_mg;
    int16_t prev_ay_mg;
    int16_t prev_az_mg;
} pico_power_policy_t;

void pico_power_policy_init(pico_power_policy_t *p);
void pico_power_policy_mark_activity(pico_power_policy_t *p);
bool pico_power_policy_on_accel(pico_power_policy_t *p, int16_t ax_mg, int16_t ay_mg, int16_t az_mg, bool valid);
void pico_power_policy_tick(pico_power_policy_t *p, uint32_t dt_ms, bool interaction_active);
uint32_t pico_power_policy_loop_wait_ms(const pico_power_policy_t *p, bool interaction_active);
uint32_t pico_power_policy_health_interval_ms(const pico_power_policy_t *p,
                                              posture_t posture,
                                              bool offline_or_incompat,
                                              int offline_misses);
/* Modem sleep adds 100-600 ms per round trip: keep the radio awake on external power and
 * for PICO_ACTIVE_WINDOW_MS after the last interaction. */
bool pico_power_policy_wifi_low_latency(const pico_power_policy_t *p, bool ext_power);
bool pico_power_policy_should_auto_sleep(const pico_power_policy_t *p,
                                         posture_t posture,
                                         bool ext_power,
                                         bool had_first_frame,
                                         bool interaction_active);

/* 1..PICO_BATT_LEVELS icon level for a 0..100 SoC (81-100% -> 5, 0-20% -> 1). */
uint8_t pico_power_policy_battery_level(uint8_t soc_pct);

/* reported_soc < 0 means nothing (or an invalid reading) was reported last. */
bool pico_power_policy_should_report_battery(int reported_soc,
                                             bool reported_ext_power,
                                             bool battery_valid,
                                             uint8_t soc_pct,
                                             bool ext_power);

#ifdef __cplusplus
}
#endif
