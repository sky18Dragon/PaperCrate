/*
 * PaperCrate pure-C99 accelerometer-only posture state machine for Read Pico (SC7A20H).
 * SC7A20H has no gyroscope; this path never synthesizes or zero-fills gyro readings.
 *
 * Verified Read Pico device coordinates from read_pico_accel_read() + hardware test:
 *   +X = portrait top (long 1216 px axis; upright on stand measured X=+862mg, Y=-3mg, Z=+361mg)
 *   +Y = portrait left / USB-C edge (short 684 px axis; 90 deg CW landscape = +Y, 90 deg CCW = -Y)
 *   +Z = face-up normal out of glass (flat on desk measured X=28mg, Y=-76mg, Z=+900mg)
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define POSTURE_ACCEL_WIN 8

typedef enum {
    POSTURE_UNKNOWN = 0,
    POSTURE_LANDSCAPE,
    POSTURE_PORTRAIT,
    POSTURE_FLAT,
} posture_t;

typedef enum {
    POSTURE_EVT_NONE = 0,
    POSTURE_EVT_LANDSCAPE,
    POSTURE_EVT_PORTRAIT,
} posture_event_t;

typedef struct {
    posture_t stable;
    posture_t last_cand;
    bool landscape_flip_180;
    bool last_cand_flip_180;
    uint32_t cand_ms;
    uint32_t posture_cooldown_ms;
    uint32_t invalid_streak;
    bool tilt_enabled;

    bool filter_init;
    float lp_x;
    float lp_y;
    float lp_z;

    float win_x[POSTURE_ACCEL_WIN];
    float win_y[POSTURE_ACCEL_WIN];
    float win_z[POSTURE_ACCEL_WIN];
    uint8_t win_count;
    uint8_t win_idx;
} posture_fsm_t;

/** Initialize the Read Pico accelerometer-only posture FSM (tilt disabled in v1). */
void posture_fsm_init(posture_fsm_t *fsm);

/** Update posture FSM with one SC7A20H device-frame sample (g) and validity flag. */
posture_event_t posture_fsm_update_accel_only(posture_fsm_t *fsm, uint32_t dt_ms,
                                              float ax_g, float ay_g, float az_g,
                                              bool sample_valid);

/** Return lowercase protocol posture string ("landscape", "portrait", "flat", "unknown"). */
const char *posture_name(posture_t posture);

#ifdef __cplusplus
}
#endif
