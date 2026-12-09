# Copyright (c) 2026 CodeCraft AI Hardware contributors.
# SPDX-License-Identifier: Apache-2.0
# Native composition for this example; no implicit all-peripheral fallback.
set(CODECRAFT_BSP_SOURCES
    "src/bsp_epd.c"
    "src/bsp_epd_policy.c"
)
set(CODECRAFT_BSP_REQUIRES
    e0470_epaper_waveform
    epdiy
    esp_pm
    esp_timer
    freertos
    log
    read_pico
    read_pico_pmu
)
