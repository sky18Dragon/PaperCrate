/*
 * PaperCrate pure-C99 power policy state machine (P0 + P1 + P2).
 * Zero platform dependencies so it runs identically on ESP32-S3 and macOS host tests.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "posture_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Feature toggles for A/B testing and quick rollback. */
#ifndef PAPERCRATE_ENABLE_AUTO_LIGHT_SLEEP
#define PAPERCRATE_ENABLE_AUTO_LIGHT_SLEEP 1
#endif

#ifndef PAPERCRATE_ENABLE_EPD_IDLE_SLEEP
#define PAPERCRATE_ENABLE_EPD_IDLE_SLEEP 1
#endif

#ifndef PAPERCRATE_ENABLE_IMU_ONDEMAND_GYRO
#define PAPERCRATE_ENABLE_IMU_ONDEMAND_GYRO 1
#endif

#ifndef PAPERCRATE_ENABLE_AUTO_DEEP_SLEEP
#define PAPERCRATE_ENABLE_AUTO_DEEP_SLEEP 1
#endif

#define POWER_POLL_ACTIVE_MS            2000U
#define POWER_POLL_LANDSCAPE_STEADY_MS  5000U
#define POWER_POLL_PORTRAIT_IDLE_MS     15000U
#define POWER_POLL_OFFLINE_MIN_MS       5000U
#define POWER_POLL_OFFLINE_MAX_MS       30000U

#define POWER_LOOP_ACTIVE_MS            50U
#define POWER_LOOP_LANDSCAPE_IDLE_MS    100U
#define POWER_LOOP_PORTRAIT_IDLE_MS     100U

#define POWER_ACTIVE_WINDOW_MS          15000U
#define POWER_FAST_LOOP_WINDOW_MS       3000U
#define POWER_GYRO_HOLD_MS              3000U
#define POWER_EPD_IDLE_SLEEP_MS         5000U
#define POWER_AUTO_DEEP_SLEEP_MS        300000U

#define POWER_ACCEL_MOTION_DELTA_G      0.08f

typedef struct {
    bool has_ref_accel;
    float ref_ax;
    float ref_ay;
    float ref_az;

    bool epd_awake;
    uint32_t epd_idle_ms;
    uint32_t idle_ms;
    uint32_t active_window_ms;
    uint32_t fast_loop_ms;
    uint32_t gyro_hold_ms;
} power_policy_t;

void power_policy_init(power_policy_t *p);
void power_policy_note_activity(power_policy_t *p, bool wake_gyro);
void power_policy_note_epd_refresh(power_policy_t *p);
void power_policy_note_epd_slept(power_policy_t *p);

bool power_policy_update_motion(power_policy_t *p,
                                float ax, float ay, float az,
                                bool posture_transitioning,
                                bool tilt_candidate);

void power_policy_tick(power_policy_t *p, uint32_t dt_ms);

bool power_policy_want_gyro(const power_policy_t *p);
bool power_policy_should_sleep_epd(const power_policy_t *p, bool pending_confirm);

uint32_t power_policy_health_interval_ms(const power_policy_t *p,
                                         posture_t stable,
                                         bool shown_offline,
                                         int offline_misses);

uint32_t power_policy_loop_wait_ms(const power_policy_t *p,
                                   bool pending_confirm,
                                   bool touch_tracking,
                                   bool any_key_down,
                                   posture_t stable);

bool power_policy_should_auto_deep_sleep(const power_policy_t *p,
                                         posture_t stable,
                                         bool ext_power,
                                         bool pending_confirm,
                                         bool touch_tracking,
                                         bool any_key_down);

#ifdef __cplusplus
}
#endif
