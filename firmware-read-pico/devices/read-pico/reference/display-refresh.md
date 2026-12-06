# Read Pico Display Refresh & PMU VCOM Guide

## Panel Geometry & Packing

- **Controller / Panel**: `E0470_DISPLAY` (`1216 x 684` native landscape, 16-bit parallel LCD peripheral, 16 gray levels / 4 bpp).
- **Official Logical Portrait**: `684 x 1216` via `EPD_ROT_INVERTED_PORTRAIT` in `read_pico_init()`:
  - `native_x = py` (`0..1215`)
  - `native_y = 683 - px` (`0..683`)
- **4bpp Native Buffer Layout (`415,872` bytes, `608` bytes/row)**:
  - Polarity: `0 = black .. 15 = white` (`0x00` black, `0xFF` white).
  - Byte index: `framebuffer[y * 608 + (x / 2)]`.
  - Even `x` (`x % 2 == 0`): low nibble `[3:0]`.
  - Odd `x` (`x % 2 == 1`): high nibble `[7:4]`.

## Mandatory Boot & VCOM Lifecycle

1. Call `read_pico_init(&hw)` to initialize `epdiy`, `E0470_WAVEFORM`, I2C, `FCA9555`, `SY7636A`, `SC7A20H`, `read_pico_pmu`, and `CST836U`.
2. Immediately read factory-calibrated panel VCOM from the CW32L010 PMU (`read_pico_pmu_vcom_get(&mv)`) and apply it via `epd_set_vcom((uint16_t)mv)`.
3. Do not write VCOM calibration (`read_pico_pmu_vcom_set`) or expose SY7636A voltage/waveform tuning in application features.

## Refresh Ownership & Error Recovery

- Drive all `epdiy` refreshes serially from a single task or mutex-guarded context.
- Power HV rails on with `epd_poweron()`, run `read_pico_epd_use_scan(READ_PICO_EPD_SCAN_FULL)` + `epd_lcd_set_prefill_lines(32)`, call `epd_hl_update_screen_full()` for `MODE_GC16`/`MODE_GL16` (or `epd_hl_update_screen()` for `MODE_DU`), and drop rails with `epd_poweroff()` when idle.
- On `EPD_DRAW_EMPTY_LINE_QUEUE` underrun, fall back to `READ_PICO_EPD_PCLK_MIN_MHZ` (12 MHz), clear white (`epd_clear()`), and re-present with `epd_hl_update_screen_from_white(&hl, MODE_GC16, 25)`.
