# PaperCrate Milestone 0 (M0) Hardware PoC Report

- **Date**: 2026-12-03
- **Device**: Seeed Studio reTerminal Sticky (hardware revision: `unknown`)
- **Serial Port**: `/dev/cu.usbmodem5C843369951`
- **Toolchain**: `ESP-IDF v6.0.2`, `xtensa-esp-elf-gcc 15.2.0`
- **Branch**: `spike/m0-sticky-hw-poc`
- **Raw Serial Log**: `docs/m0-hw-serial.log`

---

## 1. Chip, Memory & Power Verification

| Item | Observed Result | Notes |
| --- | --- | --- |
| SoC | `ESP32-S3 (QFN56) (revision v0.2)`, 240 MHz | `MAC: b8:1f:3f:d7:81:38` |
| QSPI Flash | Winbond, physical size **32 MB** (`32768k`) | `sdkconfig.defaults` configures 16 MB address window (verified compatible) |
| PSRAM | **8 MB** Octal PSRAM (`8388608` bytes total, `8386308` free at boot), 80 MHz | SPI SRAM memory test `OK` |
| Power Latch | `GPIO45=1`, `GPIO46=1`, `ext_pwr(GPIO9)=1` | External USB-C power detected |
| Fuel Gauge (`BQ27220` @ `0x55`) | `voltage=3647 mV`, `SOC=33%` (`ESP_OK`) | Read via shared `I2C1` (`SDA=1, SCL=0`) |

---

## 2. E-Paper Panel & Refresh Benchmark

- **Panel ID Probe (`cmd 0x70`)**: `byte0=0x00, byte1=0x00` (non-`0x07`) → **SSD1677** confirmed compatible with `bsp_epd.c`.
- **Measured Refresh Timings** (including SPI frame transpose/transfer):

| Refresh Mode | Panel Wait (`bsp_epd`) | Total Call (`app_main`) | Result |
| --- | --- | --- | --- |
| 4-level grayscale full (`bsp_epd_update_gray4`) | **1220 ms** | **1393–1400 ms** | `ESP_OK` |
| Monochrome full (`bsp_epd_update(..., true)`) | **1652 ms** | **1793 ms** | `ESP_OK` |
| Monochrome fast (`bsp_epd_update(..., false)`) | **728 ms** | **859 ms** | `ESP_OK` |

**Design Implication**:
- `mono fast` completes in **~0.86 s** (ideal for responsive album browsing without full black flash).
- `gray4` completes in **~1.40 s** (even faster than `mono full` at ~1.79 s!), making the **2-second dwell → `gray4` upgrade** very snappy.

---

## 3. I2C Peripherals & Input Subsystems

### I2C1 Sensor Bus (`SDA=1, SCL=0, 100 kHz`)
- `0x44` (`SHT40`): **ACK**
- `0x51` (`PCF8563`): **ACK**
- `0x55` (`BQ27220`): **ACK**
- `0x6A` (`LSM6DS3TR-C`): **ACK**, `WHO_AM_I=0x6A`, `CTRL1_XL=0x40` / `CTRL2_G=0x40` configured (`ESP_OK`).
  - Resting telemetry sample at test angle: `imu=(-0.942, 0.087, 0.398)g` (`|x| ≈ 0.94g`). Physical portrait/landscape/tilt axis signs to be confirmed during M1 calibration.

### I2C0 Touch Bus (`SDA=3, SCL=2, 100 kHz`)
- `0x5D` (`GT911`): **ACK** after `GPIO42=1` power-on & `GPIO41` reset (`INT=21` low), `ProductID='911\0'` (`39 31 31 00`, `ESP_OK`).
- `0x14`: `ESP_ERR_NOT_FOUND` (expected since `INT=0` selects `0x5D`).

### Keys
- `AI (GPIO4)=1`, `UP (GPIO5)=1`, `DOWN (GPIO6)=1` (active-low idle state verified).

---

## 4. Next Steps (M1 & M2)
1. Visually inspect the 4-level grayscale test card currently displayed on the Sticky screen.
2. Merge validated M0 PoC knowledge / prepare M1 driver modules (`bsp_gt911`, `bsp_i2c1` shared bus + `lsm6ds3` + `bq27220`, posture state machine) and M2 Mac bridge service (`media-control` + `@neteasecloudmusicapienhanced/api` + album playback resolution).
