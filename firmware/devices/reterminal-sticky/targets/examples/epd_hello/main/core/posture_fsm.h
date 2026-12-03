/*
 * PaperCrate pure-C99 posture & tilt-gesture state machine.
 * Zero platform dependencies so it runs identically on ESP32-S3 and macOS host tests.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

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
    POSTURE_EVT_TILT_PREV,
    POSTURE_EVT_TILT_NEXT,
} posture_event_t;

typedef enum {
    TILT_IDLE = 0,
    TILT_ACTIVE,
    TILT_CANCELLED,
} tilt_phase_t;

typedef struct {
    posture_t stable;
    posture_t last_cand;
    uint32_t cand_ms;
    uint32_t posture_cooldown_ms;

    tilt_phase_t tilt_phase;
    bool tilt_armed;
    int tilt_dir;
    uint32_t tilt_ms;
    uint32_t tilt_cooldown_ms;
} posture_fsm_t;

void posture_fsm_init(posture_fsm_t *fsm);

posture_event_t posture_fsm_update(posture_fsm_t *fsm, uint32_t dt_ms,
                                   float ax, float ay, float az,
                                   float gx_dps, float gy_dps, float gz_dps);

const char *posture_name(posture_t posture);

#ifdef __cplusplus
}
#endif
