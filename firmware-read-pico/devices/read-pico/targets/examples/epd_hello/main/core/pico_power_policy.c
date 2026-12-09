#include "pico_power_policy.h"

#include <stdlib.h>
#include <string.h>

static int abs_diff_i16(int16_t a, int16_t b)
{
    int d = (int)a - (int)b;
    return (d < 0) ? -d : d;
}

void pico_power_policy_init(pico_power_policy_t *p)
{
    if (!p) return;
    memset(p, 0, sizeof(*p));
}

void pico_power_policy_mark_activity(pico_power_policy_t *p)
{
    if (!p) return;
    p->idle_ms = 0;
}

bool pico_power_policy_on_accel(pico_power_policy_t *p, int16_t ax_mg, int16_t ay_mg, int16_t az_mg, bool valid)
{
    if (!p || !valid) return false;

    bool moved = false;
    if (p->has_prev_accel) {
        int l1_delta = abs_diff_i16(ax_mg, p->prev_ax_mg) +
                       abs_diff_i16(ay_mg, p->prev_ay_mg) +
                       abs_diff_i16(az_mg, p->prev_az_mg);
        if (l1_delta >= PICO_ACCEL_MOTION_DELTA_MG) {
            p->idle_ms = 0;
            moved = true;
        }
    }

    p->has_prev_accel = true;
    p->prev_ax_mg = ax_mg;
    p->prev_ay_mg = ay_mg;
    p->prev_az_mg = az_mg;
    return moved;
}

void pico_power_policy_tick(pico_power_policy_t *p, uint32_t dt_ms, bool interaction_active)
{
    if (!p) return;
    if (interaction_active) {
        p->idle_ms = 0;
        return;
    }
    if (dt_ms > UINT32_MAX - p->idle_ms) {
        p->idle_ms = UINT32_MAX;
    } else {
        p->idle_ms += dt_ms;
    }
}

uint32_t pico_power_policy_loop_wait_ms(const pico_power_policy_t *p, bool interaction_active)
{
    if (interaction_active || !p || p->idle_ms < PICO_ACTIVE_WINDOW_MS) {
        return PICO_LOOP_ACTIVE_MS;
    }
    return PICO_LOOP_IDLE_MS;
}

uint32_t pico_power_policy_health_interval_ms(const pico_power_policy_t *p,
                                              posture_t posture,
                                              bool offline_or_incompat,
                                              int offline_misses)
{
    if (offline_or_incompat) {
        int shift = (offline_misses > 3) ? (offline_misses - 3) : 0;
        if (shift > 4) shift = 4;
        uint32_t backoff = PICO_OFFLINE_BACKOFF_MIN_MS << shift;
        if (backoff > PICO_OFFLINE_BACKOFF_MAX_MS) {
            backoff = PICO_OFFLINE_BACKOFF_MAX_MS;
        }
        return backoff;
    }

    if (!p || p->idle_ms < PICO_ACTIVE_WINDOW_MS) {
        return PICO_HEALTH_POLL_ACTIVE_MS;
    }

    if (posture == POSTURE_LANDSCAPE) {
        return PICO_HEALTH_POLL_LANDSCAPE_MS;
    }
    return PICO_HEALTH_POLL_PORTRAIT_MS;
}

bool pico_power_policy_should_auto_sleep(const pico_power_policy_t *p,
                                         posture_t posture,
                                         bool ext_power,
                                         bool had_first_frame,
                                         bool interaction_active)
{
#if PAPERCRATE_PICO_ENABLE_AUTO_IDLE_SLEEP
    if (!p || ext_power || !had_first_frame || interaction_active) {
        return false;
    }
    if (posture != POSTURE_PORTRAIT) {
        return false;
    }
    return p->idle_ms >= PICO_PORTRAIT_IDLE_SLEEP_MS;
#else
    (void)p;
    (void)posture;
    (void)ext_power;
    (void)had_first_frame;
    (void)interaction_active;
    return false;
#endif
}
