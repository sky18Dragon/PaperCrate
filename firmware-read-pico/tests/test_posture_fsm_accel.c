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
    run_step_ms(&fsm, 1200, 0.0f, 0.0f, 0.98f, true, &evt, &count);
    assert(fsm.stable == POSTURE_FLAT);
    assert(count == 0);
    assert(evt == POSTURE_EVT_NONE);
}

static void test_landscape_and_portrait_transitions(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    posture_event_t evt = POSTURE_EVT_NONE;
    int count = 0;
    /* Note: first 2 samples fill window before win_count >= 3, then 800 ms dwell => triggers around 900-950 ms */
    run_step_ms(&fsm, 1000, 0.95f, 0.05f, 0.25f, true, &evt, &count);
    assert(fsm.stable == POSTURE_LANDSCAPE);
    assert(evt == POSTURE_EVT_LANDSCAPE);
    assert(count == 1);

    /* Wait out 1500 ms cooldown then stand upright portrait */
    evt = POSTURE_EVT_NONE;
    count = 0;
    run_step_ms(&fsm, 1550, 0.95f, 0.05f, 0.25f, true, &evt, &count);
    assert(count == 0);

    run_step_ms(&fsm, 1300, 0.05f, 0.95f, 0.25f, true, &evt, &count);
    assert(fsm.stable == POSTURE_PORTRAIT);
    assert(evt == POSTURE_EVT_PORTRAIT);
    assert(count == 1);
}

static void test_shaking_walking_jitter_rejected(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    /* Start settled in landscape */
    run_step_ms(&fsm, 1000, 0.96f, 0.02f, 0.20f, true, NULL, NULL);
    assert(fsm.stable == POSTURE_LANDSCAPE);

    /* Wait out cooldown */
    run_step_ms(&fsm, 1600, 0.96f, 0.02f, 0.20f, true, NULL, NULL);

    /* Shaking / walking jitter while near portrait should NOT trigger */
    int count = 0;
    for (int i = 0; i < 40; i++) {
        float jitter = (i % 2 == 0) ? 0.35f : -0.35f;
        posture_event_t e = posture_fsm_update_accel_only(&fsm, 50, 0.05f, 0.95f + jitter, 0.25f, true);
        if (e != POSTURE_EVT_NONE) count++;
    }
    assert(count == 0);
    assert(fsm.stable == POSTURE_LANDSCAPE);
    assert(fsm.cand_ms == 0);
}

static void test_rapid_rotation_blocked_by_dwell_and_cooldown(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    run_step_ms(&fsm, 1000, 0.95f, 0.05f, 0.25f, true, NULL, NULL);
    assert(fsm.stable == POSTURE_LANDSCAPE);

    /* Flip to portrait for 500 ms then back to landscape before dwell finishes */
    int count = 0;
    run_step_ms(&fsm, 500, 0.05f, 0.95f, 0.25f, true, NULL, &count);
    run_step_ms(&fsm, 1000, 0.95f, 0.05f, 0.25f, true, NULL, &count);
    assert(count == 0);
    assert(fsm.stable == POSTURE_LANDSCAPE);
}

static void test_invalid_sample_resets_dwell(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);

    /* 700 ms valid landscape, not yet transitioned */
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

int main(void)
{
    test_flat_desk();
    test_landscape_and_portrait_transitions();
    test_shaking_walking_jitter_rejected();
    test_rapid_rotation_blocked_by_dwell_and_cooldown();
    test_invalid_sample_resets_dwell();
    printf("PASS: test_posture_fsm_accel (5 suites)\n");
    return 0;
}
