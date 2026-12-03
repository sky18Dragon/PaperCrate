/*
 * Copyright (c) 2026 CodeCraft AI Hardware contributors.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Read Pico 4.7-inch E0470 e-paper BSP wrapper over MindReset read_pico + epdiy.
 * Native panel geometry: 1216 x 684 (16-bit parallel LCD, 4 bpp / 16 gray levels).
 * Official logical portrait: 684 x 1216 (EPD_ROT_INVERTED_PORTRAIT).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "read_pico_init.h"

#define BSP_EPD_WIDTH               1216
#define BSP_EPD_HEIGHT              684
#define BSP_EPD_PORTRAIT_WIDTH      684
#define BSP_EPD_PORTRAIT_HEIGHT     1216
#define BSP_EPD_BITS_PER_PIXEL      4

#define BSP_EPD_GRAY16_STRIDE       (BSP_EPD_WIDTH / 2)
#define BSP_EPD_GRAY16_FRAME_BYTES  (BSP_EPD_GRAY16_STRIDE * BSP_EPD_HEIGHT)

#define BSP_EPD_MONO_STRIDE         (BSP_EPD_WIDTH / 8)
#define BSP_EPD_MONO_FRAME_BYTES    (BSP_EPD_MONO_STRIDE * BSP_EPD_HEIGHT)

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize Read Pico hardware (`read_pico_init`), read factory VCOM from the
 * CW32L010 PMU (`read_pico_pmu_vcom_get`) and apply via `epd_set_vcom`, then
 * clear the panel reference buffer to white. Task context only. */
esp_err_t bsp_epd_init(void);

/* Present a native 1216x684 4bpp frame (415,872 bytes: 0=black..15=white,
 * even x in low nibble [3:0], odd x in high nibble [7:4]).
 * `full_gc16 == true` runs MODE_GC16; `false` runs MODE_GL16 full-pixel update. */
esp_err_t bsp_epd_update_gray16(const uint8_t *frame_415872, bool full_gc16);

/* Expand and present a native 1216x684 1bpp MSB-first frame (103,968 bytes:
 * 1=white, 0=black). `full_refresh == true` uses MODE_GC16; `false` uses MODE_DU. */
esp_err_t bsp_epd_update_mono(const uint8_t *frame_103968, bool full_refresh);

/* Paint front framebuffer white and run a full GC16 clear. */
esp_err_t bsp_epd_clear_white(void);

/* Drop HV EPD rails when idle. */
void bsp_epd_poweroff_rails(void);

/* Return true if factory VCOM was successfully loaded from CW32L010 PMU. */
bool bsp_epd_vcom_loaded(int *out_mv);

/* Access initialized Read Pico hardware handle (NULL before bsp_epd_init). */
read_pico_handle_t *bsp_epd_hw(void);

#ifdef __cplusplus
}
#endif
