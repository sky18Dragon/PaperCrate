/*
 * Copyright (c) 2026 CodeCraft AI Hardware contributors.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "bsp_epd_policy.h"

void bsp_epd_refresh_policy_init(bsp_epd_refresh_policy_t *policy)
{
    if (!policy) return;
    policy->gl16_since_gc16 = 0U;
    policy->du_since_gc16 = 0U;
    policy->du_burst_count = 0U;
}

bool bsp_epd_refresh_policy_should_use_gc16(const bsp_epd_refresh_policy_t *policy, bool caller_force_gc16)
{
    if (caller_force_gc16) return true;
    if (!policy) return false;
    return (policy->gl16_since_gc16 >= BSP_EPD_GC16_CADENCE_GL16) ||
           (policy->du_burst_count >= BSP_EPD_GC16_AFTER_DU_BURST);
}

void bsp_epd_refresh_policy_on_gray16(bsp_epd_refresh_policy_t *policy, bool used_gc16)
{
    if (!policy) return;
    if (used_gc16) {
        policy->gl16_since_gc16 = 0U;
        policy->du_since_gc16 = 0U;
        policy->du_burst_count = 0U;
    } else {
        policy->gl16_since_gc16++;
        policy->du_burst_count = 0U;
    }
}

void bsp_epd_refresh_policy_on_mono(bsp_epd_refresh_policy_t *policy, bool used_gc16)
{
    if (!policy) return;
    if (used_gc16) {
        policy->gl16_since_gc16 = 0U;
        policy->du_since_gc16 = 0U;
        policy->du_burst_count = 0U;
    } else {
        policy->du_since_gc16++;
        policy->du_burst_count++;
    }
}
