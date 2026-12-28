#include <assert.h>
#include <stdio.h>

#include "pico_power_policy.h"

static void test_active_window_and_intervals(void)
{
    pico_power_policy_t p;
    pico_power_policy_init(&p);

    assert(pico_power_policy_loop_wait_ms(&p, false) == PICO_LOOP_ACTIVE_MS);
    assert(pico_power_policy_health_interval_ms(&p, POSTURE_PORTRAIT, false, 0) == PICO_HEALTH_POLL_ACTIVE_MS);
    assert(pico_power_policy_health_interval_ms(&p, POSTURE_LANDSCAPE, false, 0) == PICO_HEALTH_POLL_ACTIVE_MS);

    pico_power_policy_tick(&p, 9999, false);
    assert(pico_power_policy_loop_wait_ms(&p, false) == PICO_LOOP_ACTIVE_MS);
    assert(pico_power_policy_health_interval_ms(&p, POSTURE_PORTRAIT, false, 0) == PICO_HEALTH_POLL_ACTIVE_MS);

    pico_power_policy_tick(&p, 1, false);
    assert(pico_power_policy_loop_wait_ms(&p, false) == PICO_LOOP_IDLE_MS);
    /* Portrait now-playing polls faster than the landscape record shelf. */
    assert(pico_power_policy_health_interval_ms(&p, POSTURE_PORTRAIT, false, 0) == PICO_HEALTH_POLL_PLAYING_MS);
    assert(pico_power_policy_health_interval_ms(&p, POSTURE_LANDSCAPE, false, 0) == PICO_HEALTH_POLL_SHELF_MS);
    assert(pico_power_policy_health_interval_ms(&p, POSTURE_FLAT, false, 0) == PICO_HEALTH_POLL_SHELF_MS);

    assert(pico_power_policy_loop_wait_ms(&p, true) == PICO_LOOP_ACTIVE_MS);
    pico_power_policy_mark_activity(&p);
    assert(p.idle_ms == 0);
    assert(pico_power_policy_loop_wait_ms(&p, false) == PICO_LOOP_ACTIVE_MS);
}

static void test_offline_backoff(void)
{
    pico_power_policy_t p;
    pico_power_policy_init(&p);

    assert(pico_power_policy_health_interval_ms(&p, POSTURE_PORTRAIT, true, 0) == 5000U);
    assert(pico_power_policy_health_interval_ms(&p, POSTURE_PORTRAIT, true, 3) == 5000U);
    assert(pico_power_policy_health_interval_ms(&p, POSTURE_PORTRAIT, true, 4) == 10000U);
    assert(pico_power_policy_health_interval_ms(&p, POSTURE_PORTRAIT, true, 5) == 20000U);
    assert(pico_power_policy_health_interval_ms(&p, POSTURE_PORTRAIT, true, 6) == 30000U);
    assert(pico_power_policy_health_interval_ms(&p, POSTURE_PORTRAIT, true, 10) == 30000U);
}

static void test_accel_motion_delta(void)
{
    pico_power_policy_t p;
    pico_power_policy_init(&p);

    assert(!pico_power_policy_on_accel(&p, 862, -3, 361, true));
    pico_power_policy_tick(&p, 25000, false);
    assert(p.idle_ms == 25000U);

    /* Tiny sensor noise (< 50 mg L1) must NOT reset idle timer */
    assert(!pico_power_policy_on_accel(&p, 872, 7, 371, true));
    assert(p.idle_ms == 25000U);

    /* Invalid sample must NOT reset or overwrite baseline */
    assert(!pico_power_policy_on_accel(&p, 0, 0, 0, false));
    assert(p.idle_ms == 25000U);

    /* Meaningful pickup/movement (>= 150 mg L1) resets idle_ms */
    assert(pico_power_policy_on_accel(&p, 750, 40, 390, true));
    assert(p.idle_ms == 0);
}

static void test_auto_sleep_gating(void)
{
    pico_power_policy_t p;
    pico_power_policy_init(&p);

    pico_power_policy_tick(&p, PICO_SHELF_IDLE_SLEEP_MS - 1U, false);
    assert(!pico_power_policy_should_auto_sleep(&p, POSTURE_LANDSCAPE, false, true, false));

    pico_power_policy_tick(&p, 1U, false);
    assert(pico_power_policy_should_auto_sleep(&p, POSTURE_LANDSCAPE, false, true, false));

    /* Suppressed on ext_power, other postures, missing first frame, or active interaction */
    assert(!pico_power_policy_should_auto_sleep(&p, POSTURE_LANDSCAPE, true, true, false));
    assert(!pico_power_policy_should_auto_sleep(&p, POSTURE_PORTRAIT, false, true, false));
    assert(!pico_power_policy_should_auto_sleep(&p, POSTURE_FLAT, false, true, false));
    assert(!pico_power_policy_should_auto_sleep(&p, POSTURE_UNKNOWN, false, true, false));
    assert(!pico_power_policy_should_auto_sleep(&p, POSTURE_LANDSCAPE, false, false, false));
    assert(!pico_power_policy_should_auto_sleep(&p, POSTURE_LANDSCAPE, false, true, true));

    pico_power_policy_tick(&p, 50U, true);
    assert(p.idle_ms == 0);
}

static void test_stable_landscape_shelf_reaches_auto_sleep(void)
{
    posture_fsm_t fsm;
    pico_power_policy_t p;
    posture_fsm_init(&fsm);
    pico_power_policy_init(&p);

    bool sleeps = false;
    for (unsigned elapsed = 0; elapsed < PICO_SHELF_IDLE_SLEEP_MS + 3000U; elapsed += 50U) {
        posture_event_t event = posture_fsm_update_accel_only(&fsm, 50, 0.02f, -0.92f, 0.35f, true);
        if (event != POSTURE_EVT_NONE) pico_power_policy_mark_activity(&p);
        (void)pico_power_policy_on_accel(&p, 20, -920, 350, true);
        bool transitioning = fsm.cand_ms > 0;
        pico_power_policy_tick(&p, 50, transitioning);
        if (pico_power_policy_should_auto_sleep(&p, fsm.stable, false, true, transitioning)) {
            sleeps = true;
            break;
        }
    }
    assert(fsm.stable == POSTURE_LANDSCAPE);
    assert(fsm.cand_ms == 0);
    assert(sleeps);
}

static void test_battery_report_on_icon_level_only(void)
{
    assert(pico_power_policy_battery_level(0) == 1U);
    assert(pico_power_policy_battery_level(20) == 1U);
    assert(pico_power_policy_battery_level(21) == 2U);
    assert(pico_power_policy_battery_level(81) == 5U);
    assert(pico_power_policy_battery_level(100) == 5U);

    /* First valid reading and charger changes always report */
    assert(pico_power_policy_should_report_battery(-1, false, true, 64, false));
    assert(pico_power_policy_should_report_battery(64, false, true, 64, true));
    /* Drift inside one icon level stays silent */
    assert(!pico_power_policy_should_report_battery(62, false, true, 79, false));
    /* Level crossing with >= 2% movement reports; 1% jitter across the edge does not */
    assert(pico_power_policy_should_report_battery(79, false, true, 81, false));
    assert(!pico_power_policy_should_report_battery(80, false, true, 81, false));
    /* Invalid PMU reading reports once (battery -> null), then stays silent */
    assert(pico_power_policy_should_report_battery(64, false, false, 0, false));
    assert(!pico_power_policy_should_report_battery(-1, false, false, 0, false));
}

static void test_wifi_low_latency_window(void)
{
    pico_power_policy_t p;
    pico_power_policy_init(&p);
    assert(pico_power_policy_wifi_low_latency(&p, false));
    pico_power_policy_tick(&p, PICO_ACTIVE_WINDOW_MS - 1U, false);
    assert(pico_power_policy_wifi_low_latency(&p, false));
    pico_power_policy_tick(&p, 1U, false);
    assert(!pico_power_policy_wifi_low_latency(&p, false));
    assert(pico_power_policy_wifi_low_latency(&p, true));
    pico_power_policy_mark_activity(&p);
    assert(pico_power_policy_wifi_low_latency(&p, false));
}

int main(void)
{
    test_active_window_and_intervals();
    test_offline_backoff();
    test_accel_motion_delta();
    test_auto_sleep_gating();
    test_stable_landscape_shelf_reaches_auto_sleep();
    test_battery_report_on_icon_level_only();
    test_wifi_low_latency_window();
    printf("PASS: test_pico_power_policy (7 suites)\n");
    return 0;
}
