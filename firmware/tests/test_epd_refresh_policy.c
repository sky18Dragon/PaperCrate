#include <assert.h>
#include <stdio.h>

#include "epd_refresh_policy.h"

static void test_seed_prev_from_gray4_all_combinations(void)
{
    /* Byte 0 gray4: [0, 1, 2, 3] = 0b00_01_10_11 = 0x1B
     * Byte 1 gray4: [3, 2, 1, 0] = 0b11_10_01_00 = 0xE4
     * Mono target:  [1, 1, 0, 0,  0, 0, 1, 1]   = 0xC3
     * Expected prev:
     *   bit 7 (g=0, m=1) -> 0
     *   bit 6 (g=1, m=1) -> m^1 = 0
     *   bit 5 (g=2, m=0) -> m^1 = 1
     *   bit 4 (g=3, m=0) -> 1
     *   bit 3 (g=3, m=0) -> 1
     *   bit 2 (g=2, m=0) -> m^1 = 1
     *   bit 1 (g=1, m=1) -> m^1 = 0
     *   bit 0 (g=0, m=1) -> 0
     * => 0b0011_1100 = 0x3C
     *
     * Second mono byte:
     * Byte 2 gray4: [1, 1, 2, 2] = 0b01_01_10_10 = 0x5A
     * Byte 3 gray4: [0, 3, 0, 3] = 0b00_11_00_11 = 0x33
     * Mono target:  [0, 1, 0, 1,  1, 0, 0, 1]   = 0x59
     * Expected prev:
     *   bit 7 (g=1, m=0) -> 1
     *   bit 6 (g=1, m=1) -> 0
     *   bit 5 (g=2, m=0) -> 1
     *   bit 4 (g=2, m=1) -> 0
     *   bit 3 (g=0, m=1) -> 0
     *   bit 2 (g=3, m=0) -> 1
     *   bit 1 (g=0, m=0) -> 0
     *   bit 0 (g=3, m=1) -> 1
     * => 0b1010_0101 = 0xA5
     */
    const uint8_t gray4[4] = {0x1B, 0xE4, 0x5A, 0x33};
    const uint8_t target[2] = {0xC3, 0x59};
    uint8_t prev[2] = {0};

    epd_seed_prev_from_gray4(gray4, target, prev, sizeof(target));
    assert(prev[0] == 0x3C);
    assert(prev[1] == 0xA5);

    printf("[PASS] test_seed_prev_from_gray4_all_combinations\n");
}

static void test_periodic_clean_at_9th_fast_update(void)
{
    epd_refresh_policy_t p;
    int64_t t = 1000000LL;
    epd_refresh_policy_init(&p, t);

    for (unsigned i = 1; i < EPD_FAST_CLEAN_COUNT; i++) {
        assert(epd_refresh_policy_should_clean_mono(&p) == false);
        epd_refresh_policy_record_mono(&p, false, true, t + (int64_t)i * 100000LL);
        assert(p.fast_count == i);
        assert(p.gray4_pending == true);
    }

    /* 9th mono refresh triggers 1-bit full clean and resets fast_count */
    assert(epd_refresh_policy_should_clean_mono(&p) == true);
    epd_refresh_policy_record_mono(&p, true, true, t + 900000LL);
    assert(p.fast_count == 0U);
    assert(epd_refresh_policy_should_clean_mono(&p) == false);
    assert(p.gray4_pending == true);

    /* gray4 polish resets both fast_count and gray4_pending */
    epd_refresh_policy_record_mono(&p, false, true, t + 1000000LL);
    assert(p.fast_count == 1U);
    epd_refresh_policy_record_gray4(&p, t + 11000000LL);
    assert(p.fast_count == 0U);
    assert(p.gray4_pending == false);

    printf("[PASS] test_periodic_clean_at_9th_fast_update\n");
}

static void test_idle_10s_gray4_upgrade_and_gating(void)
{
    epd_refresh_policy_t p;
    int64_t t0 = 5000000LL;
    epd_refresh_policy_init(&p, t0);

    /* Not pending initially */
    assert(epd_refresh_policy_should_upgrade_gray4(&p, true, false, false, true, false, false,
                                                   t0 + 20000000LL) == false);

    /* Non-upgradable mono update (e.g., status view) leaves gray4_pending false */
    epd_refresh_policy_record_mono(&p, false, false, t0);
    assert(p.gray4_pending == false);

    /* Upgradable mono update arms gray4_pending */
    epd_refresh_policy_record_mono(&p, false, true, t0);
    assert(p.gray4_pending == true);

    /* Just before 10s */
    assert(epd_refresh_policy_should_upgrade_gray4(&p, true, false, false, true, false, false,
                                                   t0 + 9999000LL) == false);
    /* Exactly 10s */
    assert(epd_refresh_policy_should_upgrade_gray4(&p, true, false, false, true, false, false,
                                                   t0 + 10000000LL) == true);

    /* Blocked when allow_view=false, pending_confirm, shown_offline, !has_album_frame, touch, or key */
    assert(epd_refresh_policy_should_upgrade_gray4(&p, false, false, false, true, false, false,
                                                   t0 + 15000000LL) == false);
    assert(epd_refresh_policy_should_upgrade_gray4(&p, true, true, false, true, false, false,
                                                   t0 + 15000000LL) == false);
    assert(epd_refresh_policy_should_upgrade_gray4(&p, true, false, true, true, false, false,
                                                   t0 + 15000000LL) == false);
    assert(epd_refresh_policy_should_upgrade_gray4(&p, true, false, false, false, false, false,
                                                   t0 + 15000000LL) == false);
    assert(epd_refresh_policy_should_upgrade_gray4(&p, true, false, false, true, true, false,
                                                   t0 + 15000000LL) == false);
    assert(epd_refresh_policy_should_upgrade_gray4(&p, true, false, false, true, false, true,
                                                   t0 + 15000000LL) == false);

    /* User activity resets the 10s idle timer */
    int64_t t_act = t0 + 9000000LL;
    epd_refresh_policy_note_activity(&p, t_act);
    assert(epd_refresh_policy_should_upgrade_gray4(&p, true, false, false, true, false, false,
                                                   t_act + 9999000LL) == false);
    assert(epd_refresh_policy_should_upgrade_gray4(&p, true, false, false, true, false, false,
                                                   t_act + 10000000LL) == true);

    printf("[PASS] test_idle_10s_gray4_upgrade_and_gating\n");
}

int main(void)
{
    test_seed_prev_from_gray4_all_combinations();
    test_periodic_clean_at_9th_fast_update();
    test_idle_10s_gray4_upgrade_and_gating();
    return 0;
}
