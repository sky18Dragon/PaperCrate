#include <assert.h>
#include <stdio.h>

#include "bsp_epd_policy.h"
#include "e0470_epaper_waveform.h"

static void test_epdw_boot_and_all_14_zones(void)
{
    e0470_waveform_init();
    assert(e0470_waveform_epdw_valid());

    e0470_temp_zone_info_t info;
    e0470_waveform_get_zone_info(&info);
    assert(info.using_epdw);
    assert(info.zone_index == 8);
    assert(info.temp_min_c == 24 && info.temp_max_c == 27);
    assert(info.du_phases == 20);
    assert(info.gc16_phases == 48);
    assert(info.gl16_phases == 48);
    assert(info.gl16_white_tick_phase == 45);

    const int probe_temps[14] = { -5, 4, 7, 10, 13, 16, 19, 22, 25, 28, 31, 35, 40, 55 };
    const int exp_du[14]      = { 74, 74, 58, 44, 32, 32, 26, 23, 20, 20, 20, 20, 20, 14 };
    const int exp_gray[14]    = { 178, 178, 146, 116, 87, 87, 67, 57, 48, 44, 44, 44, 44, 33 };
    const int exp_tick[14]    = { 175, 175, 143, 113, 84, 84, 64, 54, 45, 38, 38, 38, 38, 30 };

    /* Sweep up and down, forcing zone switches past hysteresis deadbands. */
    for (int i = 0; i < 14; i++) {
        /* Jump via extreme opposite zone first so hysteresis never blocks the target probe. */
        (void)e0470_waveform_select_temp(i < 7 ? 55 : -5, NULL);
        (void)e0470_waveform_select_temp(probe_temps[i], &info);
        assert(info.zone_index == i);
        assert(info.du_phases == exp_du[i]);
        assert(info.gc16_phases == exp_gray[i]);
        assert(info.gl16_phases == exp_gray[i]);
        assert(info.gl16_white_tick_phase == exp_tick[i]);
        assert(e0470_waveform_phases(&E0470_WAVEFORM, 1)->phases == exp_du[i]);
        assert(e0470_waveform_phases(&E0470_WAVEFORM, 2)->phases == exp_gray[i]);
        assert(e0470_waveform_phases(&E0470_WAVEFORM, 5)->phases == exp_gray[i]);

        /* Verify GL16 white-to-white tick action=2 was applied at the expected phase. */
        const EpdWaveformPhases *gl = e0470_waveform_phases(&E0470_WAVEFORM, 5);
        assert(e0470_phase_action(gl, exp_tick[i], 15, 15) == 2);
    }

    /* Restore default 25C zone 8 for subsequent checks. */
    (void)e0470_waveform_select_temp(-5, NULL);
    (void)e0470_waveform_select_temp(25, &info);
    assert(info.zone_index == 8);
}

static void test_hysteresis_and_temp_compensation(void)
{
    assert(e0470_compensate_panel_temp(30) == 26);
    assert(e0470_compensate_panel_temp(34) == 26);
    assert(e0470_compensate_panel_temp(25) == 21);
    assert(e0470_compensate_panel_temp(24) == 20);
    assert(e0470_compensate_panel_temp(-20) == -24);
    assert(e0470_compensate_panel_temp(80) == 26);
    assert(e0470_compensate_panel_temp(-25) == E0470_DEFAULT_TEMP_C);
    assert(e0470_compensate_panel_temp(90) == E0470_DEFAULT_TEMP_C);
    assert(e0470_compensate_panel_temp(100) == E0470_DEFAULT_TEMP_C);

    /* Ensure we start at zone 8 [24, 27). */
    e0470_temp_zone_info_t info;
    (void)e0470_waveform_select_temp(-5, NULL);
    (void)e0470_waveform_select_temp(25, &info);
    assert(info.zone_index == 8);

    /* Deadband: 23 and 27 remain in zone 8; 22 drops to 7, 28 rises to 9. */
    assert(!e0470_waveform_select_temp(23, &info));
    assert(info.zone_index == 8);
    assert(!e0470_waveform_select_temp(27, &info));
    assert(info.zone_index == 8);

    assert(e0470_waveform_select_temp(22, &info));
    assert(info.zone_index == 7);

    /* Jump back to 8, then test upper threshold 28. */
    assert(e0470_waveform_select_temp(25, &info));
    assert(info.zone_index == 8);
    assert(e0470_waveform_select_temp(28, &info));
    assert(info.zone_index == 9);

    /* Boundary exemptions: zone 0 keeps <= 3 and zone 13 keeps >= 42. */
    assert(e0470_waveform_select_temp(0, &info));
    assert(info.zone_index == 0);
    assert(!e0470_waveform_select_temp(3, &info));
    assert(info.zone_index == 0);
    assert(e0470_waveform_select_temp(4, &info));
    assert(info.zone_index == 1);

    assert(e0470_waveform_select_temp(45, &info));
    assert(info.zone_index == 13);
    assert(!e0470_waveform_select_temp(42, &info));
    assert(info.zone_index == 13);
    assert(e0470_waveform_select_temp(41, &info));
    assert(info.zone_index == 12);
}

static void test_threshold_du_mapping(void)
{
    e0470_temp_zone_info_t info;
    (void)e0470_waveform_select_temp(-5, NULL);
    (void)e0470_waveform_select_temp(25, &info);

    const EpdWaveformPhases *du = e0470_waveform_phases(&E0470_WAVEFORM, 1);
    assert(du != NULL && du->phases == 20);
    for (int f = 0; f < du->phases; f++) {
        for (int from = 0; from < 16; from++) {
            int ref_black = e0470_phase_action(du, f, 0, from);
            int ref_white = e0470_phase_action(du, f, 15, from);
            for (int to = 0; to < 8; to++) {
                assert(e0470_phase_action(du, f, to, from) == ref_black);
            }
            for (int to = 8; to < 16; to++) {
                assert(e0470_phase_action(du, f, to, from) == ref_white);
            }
        }
    }
}

static void test_refresh_policy(void)
{
    bsp_epd_refresh_policy_t pol;
    bsp_epd_refresh_policy_init(&pol);

    assert(bsp_epd_refresh_policy_should_use_gc16(&pol, true));
    assert(!bsp_epd_refresh_policy_should_use_gc16(&pol, false));

    /* 6 consecutive GL16 frames trigger auto-GC16 on the 7th call. */
    for (unsigned i = 0; i < BSP_EPD_GC16_CADENCE_GL16; i++) {
        assert(!bsp_epd_refresh_policy_should_use_gc16(&pol, false));
        bsp_epd_refresh_policy_on_gray16(&pol, false);
    }
    assert(bsp_epd_refresh_policy_should_use_gc16(&pol, false));
    bsp_epd_refresh_policy_on_gray16(&pol, true);
    assert(pol.gl16_since_gc16 == 0U);
    assert(pol.du_burst_count == 0U);

    /* Any DU burst >= BSP_EPD_GC16_AFTER_DU_BURST (1) settles with GC16. */
    for (unsigned i = 0; i < BSP_EPD_GC16_AFTER_DU_BURST; i++) {
        bsp_epd_refresh_policy_on_mono(&pol, false);
    }
    assert(bsp_epd_refresh_policy_should_use_gc16(&pol, false));
    bsp_epd_refresh_policy_on_gray16(&pol, true);
    assert(pol.gl16_since_gc16 == 0U);
    assert(pol.du_since_gc16 == 0U);
    assert(pol.du_burst_count == 0U);
}

int main(void)
{
    test_epdw_boot_and_all_14_zones();
    test_hysteresis_and_temp_compensation();
    test_threshold_du_mapping();
    test_refresh_policy();
    printf("PASS: test_e0470_waveform (4 suites)\n");
    return 0;
}
