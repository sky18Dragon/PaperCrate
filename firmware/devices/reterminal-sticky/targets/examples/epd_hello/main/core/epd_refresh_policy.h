/*
 * PaperCrate pure-C99 Sticky EPD refresh & anti-ghosting policy (Plan A).
 * Zero platform dependencies so it compiles and tests identically on host and ESP32-S3.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EPD_FAST_CLEAN_COUNT       9U
#define EPD_GRAY4_IDLE_UPGRADE_MS  10000U

typedef struct {
    uint32_t fast_count;
    bool gray4_pending;
    int64_t last_activity_us;
} epd_refresh_policy_t;

/* Build a 1-bit `prev` buffer matching SSD1677 panel polarity from a 2-bpp
 * gray4 framebuffer (MSB-first, 0=black..3=white) and the 1-bpp mono target
 * (MSB-first, 0=black, 1=white):
 *   - gray 0 -> prev 0 (pure black)
 *   - gray 3 -> prev 1 (pure white)
 *   - gray 1/2 -> target ^ 1 (single directional fast pulse straight to target)
 */
void epd_seed_prev_from_gray4(const uint8_t *gray4_buf,
                              const uint8_t *mono_target,
                              uint8_t *prev_out,
                              size_t mono_bytes);

void epd_refresh_policy_init(epd_refresh_policy_t *p, int64_t now_us);
void epd_refresh_policy_note_activity(epd_refresh_policy_t *p, int64_t now_us);

/* True when the next 1-bit update reaches EPD_FAST_CLEAN_COUNT and should run
 * as a clean 1-bit full refresh to clear accumulated fast-diff ghosting. */
bool epd_refresh_policy_should_clean_mono(const epd_refresh_policy_t *p);

void epd_refresh_policy_record_mono(epd_refresh_policy_t *p,
                                    bool was_full_clean,
                                    bool allow_gray4_upgrade,
                                    int64_t now_us);

void epd_refresh_policy_record_gray4(epd_refresh_policy_t *p, int64_t now_us);

bool epd_refresh_policy_should_upgrade_gray4(const epd_refresh_policy_t *p,
                                             bool allow_view,
                                             bool pending_confirm,
                                             bool shown_offline,
                                             bool has_album_frame,
                                             bool touch_tracking,
                                             bool any_key_down,
                                             int64_t now_us);

#ifdef __cplusplus
}
#endif
