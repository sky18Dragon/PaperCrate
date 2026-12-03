# Read Pico Upstream Provenance

This directory integrates hardware support for **MindReset Read Pico** ("小纸 Pico") into CodeCraft AI Hardware.

## Upstream Source

- **Repository**: `https://github.com/MindReset/read_pico_firmware`
- **Pinned Commit**: `6a247cc94420b85c650b32a6b2c063a360070eee`
- **Local Modifications**: Source code, headers, CMake files, `Kconfig`, `idf_component.yml`, and `LICENSE` notices in `targets/examples/epd_hello/components/` are copied verbatim; upstream component `README.md` / `docs/*.md` files were omitted so the repository-wide `README.md`/`README.zh_CN.md` documentation gate passes without altering any license or code file. The board wrapper lives in `targets/bsp/`.

## Imported Components & Licenses

Each component retains its own license and copyright notices in its directory:

| Component | Upstream Path | License | Notes |
| --- | --- | --- | --- |
| `read_pico` | `components/read_pico/` | Apache-2.0 | Board bring-up (`read_pico_init`), I2C, EPD timing, FCA9555/SY7636A rails, `read_pico_flash_hpm.c` (`WHOLE_ARCHIVE`) |
| `epdiy` | `components/epdiy/` | LGPL-3.0-or-later | Trimmed upstream `epdiy` v2.0.0 fork (ESP32-S3 LCD path + `E0470_DISPLAY` only); local changes documented in `epdiy/LICENSE` |
| `e0470_epaper_waveform` | `components/e0470_epaper_waveform/` | Apache-2.0 | E0470A01 panel waveform tables (`E0470_WAVEFORM`, `E0470_FOLLOW_WAVEFORM`) |
| `read_pico_pmu` | `components/read_pico_pmu/` | Apache-2.0 | CW32L010 PMU I2C host protocol (`0x2A`) |
| `sc7a20h` | `components/sc7a20h/` | Apache-2.0 | SC7A20H 3-axis accelerometer driver (`0x19`) |
| `cst836u` | `components/cst836u/` | Apache-2.0 | CST836U 2-point capacitive touch driver (`0x15`) |
| `sy7636a` | `components/sy7636a/` | Apache-2.0 | SY7636A EPD PMIC driver (`0x62`) |
| `fca9555` | `components/fca9555/` | Apache-2.0 | FCA9555 16-bit I/O expander driver |
| `pwm_audio` | `components/pwm_audio/` | Apache-2.0 | Trimmed Espressif LEDC PWM audio helper used by `read_pico` buzzer |
