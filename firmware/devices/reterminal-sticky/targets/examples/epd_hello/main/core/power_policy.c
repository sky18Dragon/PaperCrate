#include "power_policy.h"

#include <math.h>
#include <string.h>

static uint32_t clamp_sub_u32(uint32_t val, uint32_t sub)
{
    return (val > sub) ? (val - sub) : 0U;
}

static uint32_t sat_add_u32(uint32_t val, uint32_t add)
{
    uint32_t sum = val + add;
    return (sum < val) ? UINT32_MAX : sum;
}

void power_policy_init(power_policy_t *p)
{
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->epd_awake = true;
    p->active_window_ms = POWER_ACTIVE_WINDOW_MS;
    p->fast_loop_ms = POWER_FAST_LOOP_WINDOW_MS;
    p->gyro_hold_ms = POWER_GYRO_HOLD_MS;
}

void power_policy_note_activity(power_policy_t *p, bool wake_gyro)
{
    if (!p) return;
    p->idle_ms = 0U;
    p->active_window_ms = POWER_ACTIVE_WINDOW_MS;
    p->fast_loop_ms = POWER_FAST_LOOP_WINDOW_MS;
    if (wake_gyro) {
        p->gyro_hold_ms = POWER_GYRO_HOLD_MS;
    }
}

void power_policy_note_epd_refresh(power_policy_t *p)
{
    if (!p) return;
    p->epd_awake = true;
    p->epd_idle_ms = 0U;
}

void power_policy_note_epd_slept(power_policy_t *p)
{
    if (!p) return;
    p->epd_awake = false;
    p->epd_idle_ms = 0U;
}

bool power_policy_update_motion(power_policy_t *p,
                                float ax, float ay, float az,
                                bool posture_transitioning,
                                bool tilt_candidate)
{
    if (!p) return false;

    if (!p->has_ref_accel) {
        p->has_ref_accel = true;
        p->ref_ax = ax;
        p->ref_ay = ay;
        p->ref_az = az;
    }

    float dx = ax - p->ref_ax;
    float dy = ay - p->ref_ay;
    float dz = az - p->ref_az;
    float delta = sqrtf(dx * dx + dy * dy + dz * dz);

    /* Slowly track static gravity baseline via EMA so thermal/mount drift won't pin gyro active. */
    const float alpha = 0.15f;
    p->ref_ax += alpha * dx;
    p->ref_ay += alpha * dy;
    p->ref_az += alpha * dz;

    if (delta > POWER_ACCEL_MOTION_DELTA_G || posture_transitioning || tilt_candidate) {
        p->idle_ms = 0U;
        p->gyro_hold_ms = POWER_GYRO_HOLD_MS;
        p->fast_loop_ms = POWER_FAST_LOOP_WINDOW_MS;
        return true;
    }
    return false;
}

void power_policy_tick(power_policy_t *p, uint32_t dt_ms)
{
    if (!p) return;
    p->idle_ms = sat_add_u32(p->idle_ms, dt_ms);
    if (p->epd_awake) {
        p->epd_idle_ms = sat_add_u32(p->epd_idle_ms, dt_ms);
    }
    p->active_window_ms = clamp_sub_u32(p->active_window_ms, dt_ms);
    p->fast_loop_ms = clamp_sub_u32(p->fast_loop_ms, dt_ms);
    p->gyro_hold_ms = clamp_sub_u32(p->gyro_hold_ms, dt_ms);
}

bool power_policy_want_gyro(const power_policy_t *p)
{
#if !PAPERCRATE_ENABLE_IMU_ONDEMAND_GYRO
    (void)p;
    return true;
#else
    if (!p) return false;
    return p->gyro_hold_ms > 0U;
#endif
}

bool power_policy_should_sleep_epd(const power_policy_t *p, bool pending_confirm)
{
#if !PAPERCRATE_ENABLE_EPD_IDLE_SLEEP
    (void)p;
    (void)pending_confirm;
    return false;
#else
    if (!p || pending_confirm || !p->epd_awake) return false;
    return p->epd_idle_ms >= POWER_EPD_IDLE_SLEEP_MS;
#endif
}

uint32_t power_policy_health_interval_ms(const power_policy_t *p,
                                         posture_t stable,
                                         bool shown_offline,
                                         int offline_misses)
{
    if (shown_offline) {
        int step = (offline_misses > 3) ? (offline_misses - 3) : 0;
        if (step > 3) step = 3;
        uint32_t backoff = POWER_POLL_OFFLINE_MIN_MS << step;
        return (backoff > POWER_POLL_OFFLINE_MAX_MS) ? POWER_POLL_OFFLINE_MAX_MS : backoff;
    }
    if (p && p->active_window_ms > 0U) {
        return POWER_POLL_ACTIVE_MS;
    }
    if (stable == POWER_SHELF_POSTURE) {
        return POWER_POLL_SHELF_IDLE_MS;
    }
    return POWER_POLL_PLAYING_STEADY_MS;
}

uint32_t power_policy_loop_wait_ms(const power_policy_t *p,
                                   bool pending_confirm,
                                   bool touch_tracking,
                                   bool any_key_down,
                                   posture_t stable)
{
    if (pending_confirm || touch_tracking || any_key_down) {
        return POWER_LOOP_ACTIVE_MS;
    }
    if (p && (p->fast_loop_ms > 0U || p->gyro_hold_ms > 0U)) {
        return POWER_LOOP_ACTIVE_MS;
    }
    if (stable == POWER_SHELF_POSTURE) {
        return POWER_LOOP_SHELF_IDLE_MS;
    }
    return POWER_LOOP_PLAYING_IDLE_MS;
}

bool power_policy_should_auto_deep_sleep(const power_policy_t *p,
                                         posture_t stable,
                                         bool ext_power,
                                         bool pending_confirm,
                                         bool touch_tracking,
                                         bool any_key_down)
{
#if !PAPERCRATE_ENABLE_AUTO_DEEP_SLEEP
    (void)p;
    (void)stable;
    (void)ext_power;
    (void)pending_confirm;
    (void)touch_tracking;
    (void)any_key_down;
    return false;
#else
    if (!p) return false;
    if (ext_power || stable != POWER_SHELF_POSTURE) return false;
    if (pending_confirm || touch_tracking || any_key_down) return false;
    return p->idle_ms >= POWER_AUTO_DEEP_SLEEP_MS;
#endif
}

uint8_t power_policy_battery_level(uint8_t soc_pct)
{
    const unsigned step = 100U / POWER_BATT_LEVELS;
    unsigned soc = soc_pct > 100U ? 100U : soc_pct;
    unsigned level = (soc + step - 1U) / step;
    return (uint8_t)(level < 1U ? 1U : level);
}

bool power_policy_should_report_battery(int reported_soc,
                                        bool reported_ext_power,
                                        uint8_t soc_pct,
                                        bool ext_power)
{
    if (reported_soc < 0 || ext_power != reported_ext_power) return true;
    int diff = (int)soc_pct - reported_soc;
    if (diff < 0) diff = -diff;
    return diff >= POWER_BATT_HYSTERESIS_PCT &&
           power_policy_battery_level(soc_pct) != power_policy_battery_level((uint8_t)reported_soc);
}
