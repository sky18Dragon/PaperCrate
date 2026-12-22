#include "posture_fsm.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define FLAT_AZ_THRESHOLD_G         0.88f
#define LANDSCAPE_ENTER_DEG         25.0f
#define LANDSCAPE_EXIT_DEG          35.0f
#define PORTRAIT_ENTER_DEG          65.0f
#define PORTRAIT_EXIT_DEG           55.0f

#define ACCEL_LPF_ALPHA             0.25f
#define ACCEL_NORM_MIN_G            0.82f
#define ACCEL_NORM_MAX_G            1.18f
#define ACCEL_WIN_MIN_SAMPLES       3U
#define ACCEL_WIN_MAX_SPAN_G        0.16f

#define POSTURE_STABLE_MS           800U
/* One sample adds at most this much to the dwell timer, so a loop stalled on HTTP or an
 * e-paper refresh cannot confirm a posture from a single sample (needs >= 4 samples). */
#define POSTURE_MAX_STEP_MS         200U
#define POSTURE_COOLDOWN_MS         1500U

void posture_fsm_init(posture_fsm_t *fsm)
{
    if (!fsm) return;
    memset(fsm, 0, sizeof(*fsm));
    fsm->stable = POSTURE_UNKNOWN;
    fsm->last_cand = POSTURE_UNKNOWN;
    fsm->landscape_flip_180 = false;
    fsm->last_cand_flip_180 = false;
    fsm->tilt_enabled = false;
}

const char *posture_name(posture_t posture)
{
    switch (posture) {
    case POSTURE_LANDSCAPE: return "landscape";
    case POSTURE_PORTRAIT:  return "portrait";
    case POSTURE_FLAT:      return "flat";
    default:                return "unknown";
    }
}

static posture_t classify_candidate(posture_t current_stable, float ax, float ay, float az)
{
    if (fabsf(az) > FLAT_AZ_THRESHOLD_G) {
        return POSTURE_FLAT;
    }

    float abs_ax = fabsf(ax);
    float abs_ay = fabsf(ay);
    if (abs_ax < 0.05f && abs_ay < 0.05f) {
        return POSTURE_UNKNOWN;
    }

    /* Read Pico device axes: X = portrait vertical (long), Y = portrait horizontal (short).
     * phi = angle from Y axis: 0 deg when |ay| dominates (landscape), 90 deg when |ax| dominates (portrait). */
    float phi_deg = atan2f(abs_ax, abs_ay) * (180.0f / (float)M_PI);

    if (current_stable == POSTURE_LANDSCAPE) {
        if (phi_deg <= LANDSCAPE_EXIT_DEG) return POSTURE_LANDSCAPE;
        if (phi_deg >= PORTRAIT_ENTER_DEG) return POSTURE_PORTRAIT;
        return POSTURE_UNKNOWN;
    }
    if (current_stable == POSTURE_PORTRAIT) {
        if (phi_deg >= PORTRAIT_EXIT_DEG) return POSTURE_PORTRAIT;
        if (phi_deg <= LANDSCAPE_ENTER_DEG) return POSTURE_LANDSCAPE;
        return POSTURE_UNKNOWN;
    }

    if (phi_deg <= LANDSCAPE_ENTER_DEG) return POSTURE_LANDSCAPE;
    if (phi_deg >= PORTRAIT_ENTER_DEG) return POSTURE_PORTRAIT;
    return POSTURE_UNKNOWN;
}

static bool landscape_needs_flip180(float lp_y)
{
    /* +Y points out of the left (USB-C) edge: 90 deg CW landscape puts USB-C on top (+Y > 0 -> flip 180). */
    return lp_y > 0.0f;
}

static void reset_dwell(posture_fsm_t *fsm)
{
    fsm->cand_ms = 0;
    fsm->last_cand = POSTURE_UNKNOWN;
    fsm->last_cand_flip_180 = false;
}

static float window_max_span(const posture_fsm_t *fsm)
{
    if (fsm->win_count == 0) return 0.0f;
    float min_x = fsm->win_x[0], max_x = fsm->win_x[0];
    float min_y = fsm->win_y[0], max_y = fsm->win_y[0];
    float min_z = fsm->win_z[0], max_z = fsm->win_z[0];
    for (uint8_t i = 1; i < fsm->win_count; i++) {
        if (fsm->win_x[i] < min_x) min_x = fsm->win_x[i];
        if (fsm->win_x[i] > max_x) max_x = fsm->win_x[i];
        if (fsm->win_y[i] < min_y) min_y = fsm->win_y[i];
        if (fsm->win_y[i] > max_y) max_y = fsm->win_y[i];
        if (fsm->win_z[i] < min_z) min_z = fsm->win_z[i];
        if (fsm->win_z[i] > max_z) max_z = fsm->win_z[i];
    }
    float sx = max_x - min_x;
    float sy = max_y - min_y;
    float sz = max_z - min_z;
    float max_s = (sx > sy) ? sx : sy;
    return (sz > max_s) ? sz : max_s;
}

posture_event_t posture_fsm_update_accel_only(posture_fsm_t *fsm, uint32_t dt_ms,
                                              float ax_g, float ay_g, float az_g,
                                              bool sample_valid)
{
    if (!fsm) return POSTURE_EVT_NONE;

    if (fsm->posture_cooldown_ms > dt_ms) {
        fsm->posture_cooldown_ms -= dt_ms;
    } else {
        fsm->posture_cooldown_ms = 0;
    }

    if (!sample_valid || !isfinite(ax_g) || !isfinite(ay_g) || !isfinite(az_g)) {
        reset_dwell(fsm);
        fsm->filter_init = false;
        fsm->win_count = 0;
        fsm->win_idx = 0;
        fsm->invalid_streak++;
        return POSTURE_EVT_NONE;
    }
    fsm->invalid_streak = 0;

    float mag = sqrtf(ax_g * ax_g + ay_g * ay_g + az_g * az_g);
    bool mag_ok = (mag >= ACCEL_NORM_MIN_G && mag <= ACCEL_NORM_MAX_G);

    fsm->win_x[fsm->win_idx] = ax_g;
    fsm->win_y[fsm->win_idx] = ay_g;
    fsm->win_z[fsm->win_idx] = az_g;
    fsm->win_idx = (uint8_t)((fsm->win_idx + 1U) % POSTURE_ACCEL_WIN);
    if (fsm->win_count < POSTURE_ACCEL_WIN) {
        fsm->win_count++;
    }

    bool motion_stable = mag_ok &&
                         (fsm->win_count >= ACCEL_WIN_MIN_SAMPLES) &&
                         (window_max_span(fsm) <= ACCEL_WIN_MAX_SPAN_G);

    if (!fsm->filter_init) {
        fsm->lp_x = ax_g;
        fsm->lp_y = ay_g;
        fsm->lp_z = az_g;
        fsm->filter_init = true;
    } else {
        fsm->lp_x += ACCEL_LPF_ALPHA * (ax_g - fsm->lp_x);
        fsm->lp_y += ACCEL_LPF_ALPHA * (ay_g - fsm->lp_y);
        fsm->lp_z += ACCEL_LPF_ALPHA * (az_g - fsm->lp_z);
    }

    posture_t cand = classify_candidate(fsm->stable, fsm->lp_x, fsm->lp_y, fsm->lp_z);

    if (!motion_stable || cand == POSTURE_UNKNOWN) {
        reset_dwell(fsm);
        return POSTURE_EVT_NONE;
    }

    bool cand_flip = (cand == POSTURE_LANDSCAPE) ? landscape_needs_flip180(fsm->lp_y) : false;
    if (cand == fsm->stable &&
        (cand != POSTURE_LANDSCAPE || cand_flip == fsm->landscape_flip_180)) {
        reset_dwell(fsm);
        return POSTURE_EVT_NONE;
    }

    if (cand != fsm->last_cand || (cand == POSTURE_LANDSCAPE && cand_flip != fsm->last_cand_flip_180)) {
        fsm->last_cand = cand;
        fsm->last_cand_flip_180 = cand_flip;
        fsm->cand_ms = (dt_ms > POSTURE_MAX_STEP_MS) ? POSTURE_MAX_STEP_MS : dt_ms;
    } else {
        fsm->cand_ms += (dt_ms > POSTURE_MAX_STEP_MS) ? POSTURE_MAX_STEP_MS : dt_ms;
    }

    if (fsm->cand_ms >= POSTURE_STABLE_MS &&
        fsm->posture_cooldown_ms == 0) {
        fsm->stable = cand;
        if (cand == POSTURE_LANDSCAPE) {
            fsm->landscape_flip_180 = cand_flip;
        }
        fsm->cand_ms = 0;
        fsm->posture_cooldown_ms = POSTURE_COOLDOWN_MS;
        if (cand == POSTURE_LANDSCAPE) return POSTURE_EVT_LANDSCAPE;
        if (cand == POSTURE_PORTRAIT)  return POSTURE_EVT_PORTRAIT;
    }

    return POSTURE_EVT_NONE;
}
