#include <assert.h>
#include <stdio.h>

#include "power_policy.h"

static void test_health_poll_intervals_and_backoff(void)
{
    power_policy_t p;
    power_policy_init(&p);

    assert(power_policy_health_interval_ms(&p, POSTURE_PORTRAIT, false, 0) == POWER_POLL_ACTIVE_MS);
    assert(power_policy_health_interval_ms(&p, POSTURE_LANDSCAPE, false, 0) == POWER_POLL_ACTIVE_MS);

    /* Expire the 15s active window */
    power_policy_tick(&p, POWER_ACTIVE_WINDOW_MS);
    assert(power_policy_health_interval_ms(&p, POSTURE_PORTRAIT, false, 0) == POWER_POLL_PLAYING_STEADY_MS);
    assert(power_policy_health_interval_ms(&p, POSTURE_LANDSCAPE, false, 0) == POWER_POLL_SHELF_IDLE_MS);

    /* Offline exponential backoff: 5s -> 10s -> 20s -> 30s */
    assert(power_policy_health_interval_ms(&p, POSTURE_LANDSCAPE, true, 3) == 5000U);
    assert(power_policy_health_interval_ms(&p, POSTURE_LANDSCAPE, true, 4) == 10000U);
    assert(power_policy_health_interval_ms(&p, POSTURE_LANDSCAPE, true, 5) == 20000U);
    assert(power_policy_health_interval_ms(&p, POSTURE_LANDSCAPE, true, 6) == 30000U);
    assert(power_policy_health_interval_ms(&p, POSTURE_LANDSCAPE, true, 12) == 30000U);

    printf("[PASS] test_health_poll_intervals_and_backoff\n");
}

static void test_gyro_ondemand_and_motion_trigger(void)
{
    power_policy_t p;
    power_policy_init(&p);

    assert(power_policy_want_gyro(&p) == true);
    power_policy_tick(&p, POWER_GYRO_HOLD_MS);
    assert(power_policy_want_gyro(&p) == false);

    /* Baseline resting accel sample */
    assert(power_policy_update_motion(&p, 0.0f, -0.94f, 0.34f, false, false) == false);
    assert(power_policy_want_gyro(&p) == false);

    /* Small noise within 0.08g stays off */
    assert(power_policy_update_motion(&p, 0.01f, -0.94f, 0.34f, false, false) == false);
    assert(power_policy_want_gyro(&p) == false);

    /* Significant pickup/tilt wakes gyro for 3s */
    assert(power_policy_update_motion(&p, 0.25f, -0.88f, 0.40f, false, false) == true);
    assert(power_policy_want_gyro(&p) == true);
    assert(p.idle_ms == 0U);

    power_policy_tick(&p, POWER_GYRO_HOLD_MS);
    assert(power_policy_want_gyro(&p) == false);

    /* Tilt candidate also keeps gyro awake */
    assert(power_policy_update_motion(&p, 0.25f, -0.88f, 0.40f, false, true) == true);
    assert(power_policy_want_gyro(&p) == true);

    printf("[PASS] test_gyro_ondemand_and_motion_trigger\n");
}

static void test_epd_idle_sleep(void)
{
    power_policy_t p;
    power_policy_init(&p);
    power_policy_note_epd_refresh(&p);

    power_policy_tick(&p, POWER_EPD_IDLE_SLEEP_MS - 100U);
    assert(power_policy_should_sleep_epd(&p, false) == false);

    power_policy_tick(&p, 100U);
    /* Suppressed while user is mid-browse waiting 2s dwell confirmation */
    assert(power_policy_should_sleep_epd(&p, true) == false);
    assert(power_policy_should_sleep_epd(&p, false) == true);

    power_policy_note_epd_slept(&p);
    assert(power_policy_should_sleep_epd(&p, false) == false);

    power_policy_tick(&p, POWER_EPD_IDLE_SLEEP_MS * 2U);
    assert(power_policy_should_sleep_epd(&p, false) == false);

    printf("[PASS] test_epd_idle_sleep\n");
}

static void test_loop_wait_and_auto_deep_sleep(void)
{
    power_policy_t p;
    power_policy_init(&p);

    /* Initially active window -> 50ms */
    assert(power_policy_loop_wait_ms(&p, false, false, false, POSTURE_LANDSCAPE) == POWER_LOOP_ACTIVE_MS);

    power_policy_tick(&p, POWER_FAST_LOOP_WINDOW_MS);
    assert(power_policy_loop_wait_ms(&p, false, false, false, POSTURE_LANDSCAPE) == POWER_LOOP_SHELF_IDLE_MS);
    assert(power_policy_loop_wait_ms(&p, false, false, false, POSTURE_PORTRAIT) == POWER_LOOP_PLAYING_IDLE_MS);

    /* Active touch/key/dwell forces 50ms loop immediately */
    assert(power_policy_loop_wait_ms(&p, true, false, false, POSTURE_LANDSCAPE) == POWER_LOOP_ACTIVE_MS);
    assert(power_policy_loop_wait_ms(&p, false, true, false, POSTURE_LANDSCAPE) == POWER_LOOP_ACTIVE_MS);
    assert(power_policy_loop_wait_ms(&p, false, false, true, POSTURE_LANDSCAPE) == POWER_LOOP_ACTIVE_MS);

    /* Advance to auto deep sleep threshold */
    power_policy_tick(&p, POWER_AUTO_DEEP_SLEEP_MS - POWER_FAST_LOOP_WINDOW_MS);
    assert(p.idle_ms == POWER_AUTO_DEEP_SLEEP_MS);

    /* Suppressed on USB power, portrait (now playing), flat, or active input */
    assert(power_policy_should_auto_deep_sleep(&p, POSTURE_LANDSCAPE, true, false, false, false) == false);
    assert(power_policy_should_auto_deep_sleep(&p, POSTURE_PORTRAIT, false, false, false, false) == false);
    assert(power_policy_should_auto_deep_sleep(&p, POSTURE_FLAT, false, false, false, false) == false);
    assert(power_policy_should_auto_deep_sleep(&p, POSTURE_LANDSCAPE, false, true, false, false) == false);
    assert(power_policy_should_auto_deep_sleep(&p, POSTURE_LANDSCAPE, false, false, true, false) == false);
    assert(power_policy_should_auto_deep_sleep(&p, POSTURE_LANDSCAPE, false, false, false, true) == false);

    /* Triggers on the battery-powered landscape record shelf with no active input */
    assert(power_policy_should_auto_deep_sleep(&p, POSTURE_LANDSCAPE, false, false, false, false) == true);

    /* Any interaction resets idle timer */
    power_policy_note_activity(&p, false);
    assert(power_policy_should_auto_deep_sleep(&p, POSTURE_LANDSCAPE, false, false, false, false) == false);

    printf("[PASS] test_loop_wait_and_auto_deep_sleep\n");
}

static void test_battery_level_reporting(void)
{
    assert(power_policy_battery_level(0) == 1);
    assert(power_policy_battery_level(20) == 1);
    assert(power_policy_battery_level(21) == 2);
    assert(power_policy_battery_level(80) == 4);
    assert(power_policy_battery_level(81) == 5);
    assert(power_policy_battery_level(100) == 5);
    assert(power_policy_battery_level(150) == 5);

    /* First report and charger changes always go out. */
    assert(power_policy_should_report_battery(-1, false, 50, false));
    assert(power_policy_should_report_battery(50, false, 50, true));
    /* Same icon level: no report even after large drift inside the band. */
    assert(!power_policy_should_report_battery(42, true, 58, true));
    assert(!power_policy_should_report_battery(81, true, 100, true));
    /* Level boundary needs 2% hysteresis against gauge jitter. */
    assert(!power_policy_should_report_battery(60, true, 61, true));
    assert(power_policy_should_report_battery(60, true, 62, true));
    assert(!power_policy_should_report_battery(61, false, 60, false));
    assert(power_policy_should_report_battery(62, false, 60, false));

    printf("[PASS] test_battery_level_reporting\n");
}

int main(void)
{
    test_health_poll_intervals_and_backoff();
    test_gyro_ondemand_and_motion_trigger();
    test_epd_idle_sleep();
    test_loop_wait_and_auto_deep_sleep();
    test_battery_level_reporting();
    printf("All 5 power_policy tests PASSED.\n");
    return 0;
}
