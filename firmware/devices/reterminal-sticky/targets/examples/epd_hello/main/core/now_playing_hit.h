/*
 * Portrait now-playing tap zones (480x800 portrait UI frame, origin top-left).
 *
 * These constants mirror NOW_PLAYING_LAYOUT[reterminal-sticky-v1] in
 * mac-bridge/src/papercrate/epd_renderer.py (checked by mac-bridge/tests/test_now_playing_zones.py)
 * and the table in protocol/spec.md. Pure C99, no ESP-IDF dependency (host-testable).
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NP_CANVAS_W      480
#define NP_CANVAS_H      800
#define NP_LIST_TOP      506  /* first "Up Next" row */
#define NP_ROW_H         46
#define NP_ROWS          3
#define NP_TAP_CTRL_TOP  688  /* transport row tap zone: y >= this, split into thirds */

typedef enum {
    NP_HIT_NONE = 0,
    NP_HIT_PREV,
    NP_HIT_PLAY_PAUSE,
    NP_HIT_NEXT,
    NP_HIT_UP_NEXT,
} np_hit_kind_t;

typedef struct {
    np_hit_kind_t kind;
    int row; /* 0..NP_ROWS-1 for NP_HIT_UP_NEXT, otherwise -1 */
} np_hit_t;

/* Classify a portrait tap; artwork, title and progress areas return NP_HIT_NONE. */
np_hit_t now_playing_hit(int x, int y);

/* Absolute 0-based track index for an Up Next row, or -1 when that row is empty. */
int now_playing_up_next_track(int row, int track_index, int track_count);

#ifdef __cplusplus
}
#endif
