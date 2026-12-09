/*
 * Copyright (c) 2026 CodeCraft AI Hardware contributors.
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BSP_EPD_GC16_CADENCE_GL16   4U
#define BSP_EPD_GC16_AFTER_DU_BURST 1U

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t gl16_since_gc16;
    uint32_t du_since_gc16;
    uint32_t du_burst_count;
} bsp_epd_refresh_policy_t;

void bsp_epd_refresh_policy_init(bsp_epd_refresh_policy_t *policy);
bool bsp_epd_refresh_policy_should_use_gc16(const bsp_epd_refresh_policy_t *policy, bool caller_force_gc16);
void bsp_epd_refresh_policy_on_gray16(bsp_epd_refresh_policy_t *policy, bool used_gc16);
void bsp_epd_refresh_policy_on_mono(bsp_epd_refresh_policy_t *policy, bool used_gc16);

#ifdef __cplusplus
}
#endif
