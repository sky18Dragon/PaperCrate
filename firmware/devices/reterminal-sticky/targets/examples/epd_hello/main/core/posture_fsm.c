#include "posture_fsm.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define FLAT_AZ_THRESHOLD_G         0.88f
#define LANDSCAPE_ENTER_DEG         25.0f
#define LANDSCAPE_EXIT_DEG          35.0f
#define PORTRAIT_ENTER_DEG          65.0f
#define PORTRAIT_EXIT_DEG           55.0f

#define POSTURE_STABLE_MS           800U
/* One sample adds at most this much to the dwell timer, so a loop stalled on HTTP or an
 * e-paper refresh cannot confirm a posture from a single sample (needs >= 4 samples). */
#define POSTURE_MAX_STEP_MS         200U
#define POSTURE_COOLDOWN_MS         1500U
#define GYRO_STABLE_MAX_DPS         35.0f

#define TILT_ARM_MAX_DEG            12.0f
#define TILT_TRIGGER_MIN_DEG        22.0f
#define TILT_CANCEL_MIN_DEG         52.0f
#define TILT_RETURN_MAX_DEG         14.0f
#define TILT_MIN_MS                 120U
#define TILT_MAX_MS                 900U
#define TILT_COOLDOWN_MS            1200U

void posture_fsm_init(posture_fsm_t *fsm)
{
    fsm->stable = POSTURE_UNKNOWN;
    fsm->last_cand = POSTURE_UNKNOWN;
    fsm->cand_ms = 0;
    fsm->posture_cooldown_ms = 0;

    fsm->tilt_phase = TILT_IDLE;
    fsm->tilt_armed = false;
    fsm->tilt_dir = 0;
    fsm->tilt_ms = 0;
    fsm->tilt_cooldown_ms = 0;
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

    float phi_deg = atan2f(abs_ay, abs_ax) * (180.0f / (float)M_PI);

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

static void reset_tilt(posture_fsm_t *fsm, bool armed)
{
    fsm->tilt_phase = TILT_IDLE;
    fsm->tilt_armed = armed;
    fsm->tilt_dir = 0;
    fsm->tilt_ms = 0;
}

posture_event_t posture_fsm_update(posture_fsm_t *fsm, uint32_t dt_ms,
                                   float ax, float ay, float az,
                                   float gx_dps, float gy_dps, float gz_dps)
{
    if (fsm->posture_cooldown_ms > dt_ms) {
        fsm->posture_cooldown_ms -= dt_ms;
    } else {
        fsm->posture_cooldown_ms = 0;
    }

    if (fsm->tilt_cooldown_ms > dt_ms) {
        fsm->tilt_cooldown_ms -= dt_ms;
    } else {
        fsm->tilt_cooldown_ms = 0;
    }

    float gyro_mag = sqrtf(gx_dps * gx_dps + gy_dps * gy_dps + gz_dps * gz_dps);
    posture_t cand = classify_candidate(fsm->stable, ax, ay, az);

    uint32_t step_ms = (dt_ms > POSTURE_MAX_STEP_MS) ? POSTURE_MAX_STEP_MS : dt_ms;
    if (cand != fsm->last_cand) {
        fsm->last_cand = cand;
        fsm->cand_ms = (cand != POSTURE_UNKNOWN && gyro_mag < GYRO_STABLE_MAX_DPS) ? step_ms : 0;
    } else if (cand != POSTURE_UNKNOWN && gyro_mag < GYRO_STABLE_MAX_DPS) {
        fsm->cand_ms += step_ms;
    }

    /* 1. Stable posture transitions take precedence and cancel any in-flight tilt. */
    if (cand != POSTURE_UNKNOWN && cand != fsm->stable &&
        fsm->cand_ms >= POSTURE_STABLE_MS && fsm->posture_cooldown_ms == 0) {
        fsm->stable = cand;
        fsm->cand_ms = 0;
        reset_tilt(fsm, false);

        if (cand == POSTURE_LANDSCAPE) {
            fsm->posture_cooldown_ms = POSTURE_COOLDOWN_MS;
            return POSTURE_EVT_LANDSCAPE;
        }
        if (cand == POSTURE_PORTRAIT) {
            fsm->posture_cooldown_ms = POSTURE_COOLDOWN_MS;
            return POSTURE_EVT_PORTRAIT;
        }
        /* POSTURE_FLAT intentionally holds playback state and emits no play/pause event. */
        return POSTURE_EVT_NONE;
    }

    /* 2. Tilt-and-return album switching (active only in stable landscape). */
    if (fsm->stable != POSTURE_LANDSCAPE || fsm->posture_cooldown_ms > 0 ||
        fsm->tilt_cooldown_ms > 0 || fabsf(az) > FLAT_AZ_THRESHOLD_G) {
        if (fsm->stable != POSTURE_LANDSCAPE) {
            reset_tilt(fsm, false);
        }
        return POSTURE_EVT_NONE;
    }

    float abs_ax = fabsf(ax);
    if (abs_ax < 0.05f) {
        fsm->tilt_phase = TILT_CANCELLED;
        fsm->tilt_armed = false;
        return POSTURE_EVT_NONE;
    }

    float signed_tilt_deg = atan2f(ay, abs_ax) * (180.0f / (float)M_PI);
    if (ax > 0.0f) {
        signed_tilt_deg = -signed_tilt_deg;
    }
    float abs_tilt = fabsf(signed_tilt_deg);

    if (abs_tilt >= TILT_CANCEL_MIN_DEG) {
        fsm->tilt_phase = TILT_CANCELLED;
        fsm->tilt_armed = false;
        fsm->tilt_ms = 0;
        return POSTURE_EVT_NONE;
    }

    if (fsm->tilt_phase == TILT_CANCELLED) {
        if (abs_tilt < TILT_ARM_MAX_DEG) {
            reset_tilt(fsm, true);
        }
        return POSTURE_EVT_NONE;
    }

    if (fsm->tilt_phase == TILT_IDLE) {
        if (abs_tilt < TILT_ARM_MAX_DEG) {
            fsm->tilt_armed = true;
        } else if (fsm->tilt_armed && abs_tilt >= TILT_TRIGGER_MIN_DEG) {
            fsm->tilt_phase = TILT_ACTIVE;
            fsm->tilt_dir = (signed_tilt_deg > 0.0f) ? 1 : -1;
            fsm->tilt_ms = dt_ms;
        }
        return POSTURE_EVT_NONE;
    }

    /* TILT_ACTIVE */
    fsm->tilt_ms += dt_ms;
    if (fsm->tilt_ms > TILT_MAX_MS) {
        fsm->tilt_phase = TILT_CANCELLED;
        fsm->tilt_armed = false;
        fsm->tilt_ms = 0;
        return POSTURE_EVT_NONE;
    }

    if (abs_tilt < TILT_RETURN_MAX_DEG) {
        uint32_t held = fsm->tilt_ms;
        int dir = fsm->tilt_dir;
        reset_tilt(fsm, true);
        if (held >= TILT_MIN_MS && held <= TILT_MAX_MS) {
            fsm->tilt_cooldown_ms = TILT_COOLDOWN_MS;
            return (dir > 0) ? POSTURE_EVT_TILT_NEXT : POSTURE_EVT_TILT_PREV;
        }
    }

    return POSTURE_EVT_NONE;
}
