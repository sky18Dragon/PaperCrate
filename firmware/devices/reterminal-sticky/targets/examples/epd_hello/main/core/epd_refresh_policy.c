#include "epd_refresh_policy.h"

#include <string.h>

void epd_seed_prev_from_gray4(const uint8_t *gray4_buf,
                              const uint8_t *mono_target,
                              uint8_t *prev_out,
                              size_t mono_bytes)
{
    if (!gray4_buf || !mono_target || !prev_out) {
        return;
    }

    for (size_t bi = 0; bi < mono_bytes; bi++) {
        uint8_t g_hi = gray4_buf[bi * 2U];
        uint8_t g_lo = gray4_buf[bi * 2U + 1U];
        uint8_t target = mono_target[bi];
        uint8_t out = 0;

        for (unsigned bit = 0; bit < 8U; bit++) {
            uint8_t gbyte = (bit < 4U) ? g_hi : g_lo;
            unsigned shift = 6U - 2U * (bit & 3U);
            uint8_t g = (uint8_t)((gbyte >> shift) & 0x03U);
            uint8_t m = (uint8_t)((target >> (7U - bit)) & 0x01U);
            uint8_t prev_bit;
            if (g == 0U) {
                prev_bit = 0U;
            } else if (g == 3U) {
                prev_bit = 1U;
            } else {
                prev_bit = (uint8_t)(m ^ 1U);
            }
            out = (uint8_t)(out | (uint8_t)(prev_bit << (7U - bit)));
        }
        prev_out[bi] = out;
    }
}

void epd_refresh_policy_init(epd_refresh_policy_t *p, int64_t now_us)
{
    if (!p) {
        return;
    }
    memset(p, 0, sizeof(*p));
    p->last_activity_us = now_us;
}

void epd_refresh_policy_note_activity(epd_refresh_policy_t *p, int64_t now_us)
{
    if (!p) {
        return;
    }
    p->last_activity_us = now_us;
}

bool epd_refresh_policy_should_clean_mono(const epd_refresh_policy_t *p)
{
    if (!p) {
        return false;
    }
    return (p->fast_count + 1U) >= EPD_FAST_CLEAN_COUNT;
}

void epd_refresh_policy_record_mono(epd_refresh_policy_t *p,
                                    bool was_full_clean,
                                    bool allow_gray4_upgrade,
                                    int64_t now_us)
{
    if (!p) {
        return;
    }
    p->last_activity_us = now_us;
    if (allow_gray4_upgrade) {
        p->gray4_pending = true;
    }
    if (was_full_clean) {
        p->fast_count = 0U;
    } else {
        p->fast_count++;
    }
}

void epd_refresh_policy_record_gray4(epd_refresh_policy_t *p, int64_t now_us)
{
    if (!p) {
        return;
    }
    p->fast_count = 0U;
    p->gray4_pending = false;
    p->last_activity_us = now_us;
}

bool epd_refresh_policy_should_upgrade_gray4(const epd_refresh_policy_t *p,
                                             bool allow_view,
                                             bool pending_confirm,
                                             bool shown_offline,
                                             bool has_album_frame,
                                             bool touch_tracking,
                                             bool any_key_down,
                                             int64_t now_us)
{
    if (!p || !p->gray4_pending) {
        return false;
    }
    if (!allow_view || pending_confirm || shown_offline || !has_album_frame ||
        touch_tracking || any_key_down) {
        return false;
    }
    int64_t elapsed_us = now_us - p->last_activity_us;
    return elapsed_us >= ((int64_t)EPD_GRAY4_IDLE_UPGRADE_MS * 1000LL);
}
