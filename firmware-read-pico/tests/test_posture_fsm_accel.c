#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "posture_fsm.h"

static void run_step_ms(posture_fsm_t *fsm, uint32_t total_ms,
                        float ax, float ay, float az, bool valid,
                        posture_event_t *last_nonzero_evt, int *evt_count)
{
    const uint32_t dt = 50;
    uint32_t elapsed = 0;
    while (elapsed < total_ms) {
        posture_event_t e = posture_fsm_update_accel_only(fsm, dt, ax, ay, az, valid);
        if (e != POSTURE_EVT_NONE) {
            if (last_nonzero_evt) *last_nonzero_evt = e;
            if (evt_count) (*evt_count)++;
        }
        elapsed += dt;
    }
}

static void test_flat_desk(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);
    assert(!fsm.tilt_enabled);

    posture_event_t evt = POSTURE_EVT_NONE;
    int count = 0;
    /* Flat on desk measured on hardware: X=28mg Y=-76mg Z=+900mg */
    run_step_ms(&fsm, 1200, 0.028f, -0.076f, 0.900f, true, &evt, &count);
    assert(fsm.stable == POSTURE_FLAT);
    assert(count == 0);
    assert(evt == POSTURE_EVT_NONE);
}

static void test_portrait_and_landscape_transitions(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    /* 1. Upright on wooden stand (measured hardware values: X=+862mg, Y=-3mg, Z=+361mg) */
    posture_event_t evt = POSTURE_EVT_NONE;
    int count = 0;
    run_step_ms(&fsm, 1000, 0.862f, -0.003f, 0.361f, true, &evt, &count);
    assert(fsm.stable == POSTURE_PORTRAIT);
    assert(evt == POSTURE_EVT_PORTRAIT);
    assert(count == 1);

    /* Wait out 1500 ms cooldown */
    evt = POSTURE_EVT_NONE;
    count = 0;
    run_step_ms(&fsm, 1550, 0.862f, -0.003f, 0.361f, true, &evt, &count);
    assert(count == 0);

    /* 2. Rotate 90 deg CCW -> USB-C on bottom (ay < 0, no 180 flip needed) */
    run_step_ms(&fsm, 1300, 0.02f, -0.92f, 0.35f, true, &evt, &count);
    assert(fsm.stable == POSTURE_LANDSCAPE);
    assert(fsm.landscape_flip_180 == false);
    assert(evt == POSTURE_EVT_LANDSCAPE);
    assert(count == 1);
}

static void test_landscape_180_flip_detection(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    /* Start 90 deg CW -> USB-C on top (+Y > 0 => landscape_flip_180 == true) */
    posture_event_t evt = POSTURE_EVT_NONE;
    int count = 0;
    run_step_ms(&fsm, 1000, 0.02f, 0.92f, 0.35f, true, &evt, &count);
    assert(fsm.stable == POSTURE_LANDSCAPE);
    assert(fsm.landscape_flip_180 == true);
    assert(evt == POSTURE_EVT_LANDSCAPE);
    assert(count == 1);

    /* Wait out cooldown, then flip 180 deg to USB-C on bottom (-Y < 0) */
    run_step_ms(&fsm, 1550, 0.02f, 0.92f, 0.35f, true, NULL, NULL);
    evt = POSTURE_EVT_NONE;
    count = 0;
    run_step_ms(&fsm, 1300, 0.02f, -0.92f, 0.35f, true, &evt, &count);
    assert(fsm.stable == POSTURE_LANDSCAPE);
    assert(fsm.landscape_flip_180 == false);
    assert(evt == POSTURE_EVT_LANDSCAPE);
    assert(count == 1);
}

static void test_shaking_walking_jitter_rejected(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    /* Start settled in upright portrait */
    run_step_ms(&fsm, 1000, 0.96f, 0.02f, 0.20f, true, NULL, NULL);
    assert(fsm.stable == POSTURE_PORTRAIT);

    /* Wait out cooldown */
    run_step_ms(&fsm, 1600, 0.96f, 0.02f, 0.20f, true, NULL, NULL);

    /* Shaking / walking jitter while near landscape should NOT trigger */
    int count = 0;
    for (int i = 0; i < 40; i++) {
        float jitter = (i % 2 == 0) ? 0.35f : -0.35f;
        posture_event_t e = posture_fsm_update_accel_only(&fsm, 50, 0.05f, 0.95f + jitter, 0.25f, true);
        if (e != POSTURE_EVT_NONE) count++;
    }
    assert(count == 0);
    assert(fsm.stable == POSTURE_PORTRAIT);
    assert(fsm.cand_ms == 0);
}

static void test_rapid_rotation_blocked_by_dwell_and_cooldown(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    run_step_ms(&fsm, 1000, 0.95f, 0.05f, 0.25f, true, NULL, NULL);
    assert(fsm.stable == POSTURE_PORTRAIT);

    /* Flip to landscape for 500 ms then back to portrait before dwell finishes */
    int count = 0;
    run_step_ms(&fsm, 500, 0.05f, 0.95f, 0.25f, true, NULL, &count);
    run_step_ms(&fsm, 1000, 0.95f, 0.05f, 0.25f, true, NULL, &count);
    assert(count == 0);
    assert(fsm.stable == POSTURE_PORTRAIT);
}

static void test_invalid_sample_resets_dwell(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    /* 700 ms valid portrait, not yet transitioned */
    run_step_ms(&fsm, 700, 0.95f, 0.05f, 0.25f, true, NULL, NULL);
    assert(fsm.stable == POSTURE_UNKNOWN);
    assert(fsm.cand_ms > 0);

    /* I2C read failure invalidates dwell */
    posture_event_t e = posture_fsm_update_accel_only(&fsm, 50, 0.0f, 0.0f, 0.0f, false);
    assert(e == POSTURE_EVT_NONE);
    assert(fsm.cand_ms == 0);
    assert(fsm.invalid_streak == 1);
    assert(!fsm.filter_init);

    /* NaN also rejected cleanly */
    e = posture_fsm_update_accel_only(&fsm, 50, NAN, 0.0f, 1.0f, true);
    assert(e == POSTURE_EVT_NONE);
    assert(fsm.invalid_streak == 2);
}

static void test_stalled_loop_cannot_confirm_from_one_sample(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);
    posture_event_t evt = POSTURE_EVT_NONE;
    run_step_ms(&fsm, 3000, 0.96f, 0.02f, 0.20f, true, &evt, NULL);
    assert(fsm.stable == POSTURE_PORTRAIT);

    /* Main loop blocked 3 s on a gray16 fetch; the first samples afterwards read landscape. */
    assert(posture_fsm_update_accel_only(&fsm, 3000, 0.02f, -0.92f, 0.35f, true) == POSTURE_EVT_NONE);
    assert(posture_fsm_update_accel_only(&fsm, 50, 0.02f, -0.92f, 0.35f, true) == POSTURE_EVT_NONE);
    assert(fsm.stable == POSTURE_PORTRAIT);

    /* Still confirmed once consistent samples cover the normal dwell. */
    evt = POSTURE_EVT_NONE;
    run_step_ms(&fsm, 1300, 0.02f, -0.92f, 0.35f, true, &evt, NULL);
    assert(fsm.stable == POSTURE_LANDSCAPE);
    assert(evt == POSTURE_EVT_LANDSCAPE);
}

int main(void)
{
    test_flat_desk();
    test_portrait_and_landscape_transitions();
    test_landscape_180_flip_detection();
    test_shaking_walking_jitter_rejected();
    test_rapid_rotation_blocked_by_dwell_and_cooldown();
    test_invalid_sample_resets_dwell();
    test_stalled_loop_cannot_confirm_from_one_sample();
    printf("PASS: test_posture_fsm_accel (7 suites)\n");
    return 0;
}
