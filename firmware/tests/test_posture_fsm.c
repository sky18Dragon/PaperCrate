#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "posture_fsm.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static posture_event_t step(posture_fsm_t *fsm, int steps, uint32_t dt_ms,
                            float ax, float ay, float az,
                            float gx, float gy, float gz)
{
    posture_event_t last = POSTURE_EVT_NONE;
    for (int i = 0; i < steps; i++) {
        posture_event_t e = posture_fsm_update(fsm, dt_ms, ax, ay, az, gx, gy, gz);
        if (e != POSTURE_EVT_NONE) {
            assert(last == POSTURE_EVT_NONE);
            last = e;
        }
    }
    return last;
}

static void test_wooden_stand_landscape(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);
    /* Observed M0 wooden stand resting sample: (-0.942, 0.087, 0.398)g */
    posture_event_t e = step(&fsm, 15, 50, -0.942f, 0.087f, 0.398f, 0.0f, 0.0f, 0.0f);
    assert(e == POSTURE_EVT_NONE);
    e = posture_fsm_update(&fsm, 50, -0.942f, 0.087f, 0.398f, 0.0f, 0.0f, 0.0f);
    assert(e == POSTURE_EVT_LANDSCAPE);
    assert(fsm.stable == POSTURE_LANDSCAPE);
    printf("[PASS] test_wooden_stand_landscape\n");
}

static void test_rotate_to_portrait(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);
    assert(step(&fsm, 16, 50, -0.942f, 0.087f, 0.398f, 0, 0, 0) == POSTURE_EVT_LANDSCAPE);
    /* Clear 1500 ms cooldown while staying in landscape */
    assert(step(&fsm, 32, 50, -0.942f, 0.087f, 0.398f, 0, 0, 0) == POSTURE_EVT_NONE);

    posture_event_t e = step(&fsm, 16, 50, 0.05f, -0.94f, 0.34f, 0, 0, 0);
    assert(e == POSTURE_EVT_PORTRAIT);
    assert(fsm.stable == POSTURE_PORTRAIT);
    printf("[PASS] test_rotate_to_portrait\n");
}

static void test_flat_holds_playback_state(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);
    assert(step(&fsm, 16, 50, -0.942f, 0.087f, 0.398f, 0, 0, 0) == POSTURE_EVT_LANDSCAPE);
    assert(step(&fsm, 32, 50, -0.942f, 0.087f, 0.398f, 0, 0, 0) == POSTURE_EVT_NONE);

    /* Place flat on desk (az ~ 0.99g) for 2 seconds -> POSTURE_FLAT, no play/pause event */
    posture_event_t e = step(&fsm, 40, 50, 0.02f, 0.03f, 0.99f, 0, 0, 0);
    assert(e == POSTURE_EVT_NONE);
    assert(fsm.stable == POSTURE_FLAT);
    printf("[PASS] test_flat_holds_playback_state\n");
}

static void test_bump_and_high_gyro_rejected(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);
    assert(step(&fsm, 16, 50, -0.942f, 0.087f, 0.398f, 0, 0, 0) == POSTURE_EVT_LANDSCAPE);
    assert(step(&fsm, 32, 50, -0.942f, 0.087f, 0.398f, 0, 0, 0) == POSTURE_EVT_NONE);

    /* 250 ms bump toward portrait + high gyro -> must not trigger */
    assert(step(&fsm, 5, 50, 0.05f, -0.94f, 0.34f, 0, 0, 60.0f) == POSTURE_EVT_NONE);
    /* Return to landscape */
    assert(step(&fsm, 10, 50, -0.942f, 0.087f, 0.398f, 0, 0, 0) == POSTURE_EVT_NONE);
    assert(fsm.stable == POSTURE_LANDSCAPE);
    printf("[PASS] test_bump_and_high_gyro_rejected\n");
}

static void test_tilt_pulse_and_cooldown(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);
    assert(step(&fsm, 16, 50, -0.942f, 0.087f, 0.398f, 0, 0, 0) == POSTURE_EVT_LANDSCAPE);
    /* Wait cooldown + arm at 0 deg */
    assert(step(&fsm, 35, 50, -0.94f, 0.0f, 0.34f, 0, 0, 0) == POSTURE_EVT_NONE);

    /* Tilt +30 deg for 250 ms (5 * 50ms) then return to 0 deg */
    float rad = 30.0f * (float)M_PI / 180.0f;
    float ax = -0.94f * cosf(rad);
    float ay = 0.94f * sinf(rad);
    assert(step(&fsm, 5, 50, ax, ay, 0.34f, 0, 0, 10.0f) == POSTURE_EVT_NONE);

    posture_event_t e = posture_fsm_update(&fsm, 50, -0.94f, 0.0f, 0.34f, 0, 0, 0);
    assert(e == POSTURE_EVT_TILT_NEXT);

    /* Immediate repeat tilt within 1200 ms cooldown must be suppressed */
    assert(step(&fsm, 4, 50, ax, ay, 0.34f, 0, 0, 10.0f) == POSTURE_EVT_NONE);
    assert(step(&fsm, 4, 50, -0.94f, 0.0f, 0.34f, 0, 0, 0) == POSTURE_EVT_NONE);
    printf("[PASS] test_tilt_pulse_and_cooldown\n");
}

static void test_continuous_rotation_cancels_tilt(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);
    assert(step(&fsm, 16, 50, -0.942f, 0.087f, 0.398f, 0, 0, 0) == POSTURE_EVT_LANDSCAPE);
    assert(step(&fsm, 35, 50, -0.94f, 0.0f, 0.34f, 0, 0, 0) == POSTURE_EVT_NONE);

    /* Rotate smoothly 0 -> 30 -> 60 -> 85 deg and stay in portrait */
    float degs[] = {30.0f, 60.0f, 80.0f};
    for (int i = 0; i < 3; i++) {
        float rad = degs[i] * (float)M_PI / 180.0f;
        float ax = -0.94f * cosf(rad);
        float ay = 0.94f * sinf(rad);
        assert(step(&fsm, 3, 50, ax, ay, 0.34f, 0, 0, 20.0f) == POSTURE_EVT_NONE);
    }

    /* Settle in portrait for 800 ms -> emits PORTRAIT, never TILT_* */
    posture_event_t e = step(&fsm, 16, 50, -0.05f, 0.94f, 0.34f, 0, 0, 0);
    assert(e == POSTURE_EVT_PORTRAIT);
    assert(fsm.stable == POSTURE_PORTRAIT);
    printf("[PASS] test_continuous_rotation_cancels_tilt\n");
}

static void test_stalled_loop_cannot_confirm_from_one_sample(void)
{
    posture_fsm_t fsm;
    posture_fsm_init(&fsm);
    assert(step(&fsm, 60, 50, -0.942f, 0.087f, 0.398f, 0, 0, 0) == POSTURE_EVT_LANDSCAPE);

    /* Main loop blocked 3 s on HTTP / EPD; the first sample afterwards reads portrait. */
    assert(posture_fsm_update(&fsm, 3000, 0.05f, -0.94f, 0.34f, 0, 0, 0) == POSTURE_EVT_NONE);
    assert(posture_fsm_update(&fsm, 50, 0.05f, -0.94f, 0.34f, 0, 0, 0) == POSTURE_EVT_NONE);
    assert(fsm.stable == POSTURE_LANDSCAPE);

    /* Still confirmed after the normal 800 ms of consistent samples. */
    assert(step(&fsm, 16, 50, 0.05f, -0.94f, 0.34f, 0, 0, 0) == POSTURE_EVT_PORTRAIT);
    printf("[PASS] test_stalled_loop_cannot_confirm_from_one_sample\n");
}

int main(void)
{
    test_wooden_stand_landscape();
    test_rotate_to_portrait();
    test_flat_holds_playback_state();
    test_bump_and_high_gyro_rejected();
    test_tilt_pulse_and_cooldown();
    test_continuous_rotation_cancels_tilt();
    test_stalled_loop_cannot_confirm_from_one_sample();
    printf("All 7 posture_fsm tests PASSED.\n");
    return 0;
}
