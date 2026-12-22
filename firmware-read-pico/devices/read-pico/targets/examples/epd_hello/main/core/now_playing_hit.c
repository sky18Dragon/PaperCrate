#include "now_playing_hit.h"

np_hit_t now_playing_hit(int x, int y)
{
    np_hit_t hit = {NP_HIT_NONE, -1};
    if (x < 0 || x >= NP_CANVAS_W || y < 0 || y >= NP_CANVAS_H) {
        return hit;
    }
    if (y >= NP_TAP_CTRL_TOP) {
        int third = (x * 3) / NP_CANVAS_W;
        hit.kind = (third == 0) ? NP_HIT_PREV : (third == 1) ? NP_HIT_PLAY_PAUSE : NP_HIT_NEXT;
        return hit;
    }
    if (y >= NP_LIST_TOP && y < NP_LIST_TOP + NP_ROWS * NP_ROW_H) {
        hit.kind = NP_HIT_UP_NEXT;
        hit.row = (y - NP_LIST_TOP) / NP_ROW_H;
    }
    return hit;
}

int now_playing_up_next_track(int row, int track_index, int track_count)
{
    if (row < 0 || row >= NP_ROWS || track_index < 0) {
        return -1;
    }
    int target = track_index + 1 + row;
    return (target < track_count) ? target : -1;
}
