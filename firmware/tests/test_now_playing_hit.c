#include <assert.h>
#include <stdio.h>

#include "now_playing_hit.h"

static void test_transport_thirds(void)
{
    assert(now_playing_hit(10, NP_TAP_CTRL_TOP).kind == NP_HIT_PREV);
    assert(now_playing_hit(NP_CANVAS_W / 3 - 1, NP_CANVAS_H - 1).kind == NP_HIT_PREV);
    assert(now_playing_hit(NP_CANVAS_W / 2, NP_CANVAS_H - 10).kind == NP_HIT_PLAY_PAUSE);
    assert(now_playing_hit(NP_CANVAS_W - 1, NP_CANVAS_H - 10).kind == NP_HIT_NEXT);
    assert(now_playing_hit(NP_CANVAS_W / 2, NP_TAP_CTRL_TOP - 1).kind == NP_HIT_NONE);
}

static void test_up_next_rows(void)
{
    np_hit_t first = now_playing_hit(200, NP_LIST_TOP);
    assert(first.kind == NP_HIT_UP_NEXT && first.row == 0);
    np_hit_t last = now_playing_hit(200, NP_LIST_TOP + NP_ROWS * NP_ROW_H - 1);
    assert(last.kind == NP_HIT_UP_NEXT && last.row == NP_ROWS - 1);
    assert(now_playing_hit(200, NP_LIST_TOP + NP_ROWS * NP_ROW_H).kind == NP_HIT_NONE);
    assert(now_playing_hit(200, NP_LIST_TOP - 1).kind == NP_HIT_NONE);
}

static void test_artwork_and_out_of_bounds_are_inert(void)
{
    assert(now_playing_hit(NP_CANVAS_W / 2, 150).kind == NP_HIT_NONE);
    assert(now_playing_hit(-1, NP_CANVAS_H - 10).kind == NP_HIT_NONE);
    assert(now_playing_hit(NP_CANVAS_W, NP_CANVAS_H - 10).kind == NP_HIT_NONE);
    assert(now_playing_hit(NP_CANVAS_W / 2, NP_CANVAS_H).kind == NP_HIT_NONE);
}

static void test_up_next_track_mapping(void)
{
    assert(now_playing_up_next_track(0, 5, 19) == 6);
    assert(now_playing_up_next_track(NP_ROWS - 1, 5, 19) == 5 + NP_ROWS);
    assert(now_playing_up_next_track(0, 17, 19) == 18);
    assert(now_playing_up_next_track(1, 17, 19) == -1); /* past the last track */
    assert(now_playing_up_next_track(NP_ROWS, 0, 19) == -1);
    assert(now_playing_up_next_track(0, -1, 19) == -1);
}

int main(void)
{
    test_transport_thirds();
    test_up_next_rows();
    test_artwork_and_out_of_bounds_are_inert();
    test_up_next_track_mapping();
    printf("test_now_playing_hit: 4 suites passed\n");
    return 0;
}
