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

/* Sticky interaction mapping: landscape = paused Cover Flow record shelf, portrait = now playing. */
#define POWER_SHELF_POSTURE             POSTURE_LANDSCAPE
#define POWER_PLAY_POSTURE              POSTURE_PORTRAIT

#define POWER_POLL_ACTIVE_MS            2000U
#define POWER_POLL_PLAYING_STEADY_MS    5000U
#define POWER_POLL_SHELF_IDLE_MS        15000U
#define POWER_POLL_OFFLINE_MIN_MS       5000U
#define POWER_POLL_OFFLINE_MAX_MS       30000U

#define POWER_LOOP_ACTIVE_MS            50U
#define POWER_LOOP_PLAYING_IDLE_MS      100U
#define POWER_LOOP_SHELF_IDLE_MS        100U

#define POWER_ACTIVE_WINDOW_MS          15000U
#define POWER_FAST_LOOP_WINDOW_MS       3000U
#define POWER_GYRO_HOLD_MS              3000U
#define POWER_EPD_IDLE_SLEEP_MS         5000U
#define POWER_AUTO_DEEP_SLEEP_MS        300000U

#define POWER_ACCEL_MOTION_DELTA_G      0.08f

/* Battery glyph has no percentage label: SoC is reported to the bridge only when the
 * 5-step icon level (20% each) changes, with 2% hysteresis against gauge jitter. */
#define POWER_BATT_LEVELS               5U
#define POWER_BATT_HYSTERESIS_PCT       2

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

/* 1..POWER_BATT_LEVELS icon level for a 0..100 SoC (81-100% -> 5, 0-20% -> 1). */
uint8_t power_policy_battery_level(uint8_t soc_pct);

/* reported_soc < 0 means nothing reported yet. */
bool power_policy_should_report_battery(int reported_soc,
                                        bool reported_ext_power,
                                        uint8_t soc_pct,
                                        bool ext_power);

#ifdef __cplusplus
}
#endif
