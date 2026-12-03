# Read Pico

## Overview

Compact 4.7-inch 16-level grayscale e-paper reader and development board by MindReset ("小纸 Pico" / "Read Pico"), built around ESP32-S3 with a 16-bit parallel LCD display bus, CST836U 2-point capacitive touch panel, three capacitive bezel key zones, SC7A20H 3-axis accelerometer, CW32L010 PMU, SY7636A EPD PMIC, FCA9555 I/O expander, 1-bit SDMMC TF slot, and onboard buzzer.

## Profile

| Field | Value |
| --- | --- |
| ID | read-pico |
| Format | 5 |
| Revision | unknown |
| Maintenance | unassigned |
| Maturity | experimental |

## Usage

Start from the Intent routing table below. The registered Target provides the standalone display example (`epd_hello`) over the MindReset `read_pico` and trimmed `epdiy` v2.0.0 components; see `reference/provenance.md` and `reference/display-refresh.md`. Export private applications into an isolated workspace instead of editing reference examples directly.

## Physical layout

Viewing from the front in portrait orientation (`684 × 1216` logical UI):

- 4.7-inch monochrome e-paper display (`1216 × 684` native panel; rotated via `EPD_ROT_INVERTED_PORTRAIT` in the official BSP).
- Three capacitive key zones (`KEY1`, `KEY2`, `KEY3`) along the lower touch bezel below the display area.
- Native USB Serial/JTAG console over USB-C, TF card slot on 1-bit SDMMC, and hardware PMU power key managed by the CW32L010 PMU.

## Specs

### Platform

- ESP-IDF (`v6.1`, `read_pico_flash_hpm.c` requires `esp_flash_chips/spi_flash_override.h` introduced in v6)

### Controller

- Main controller: ESP32-S3
- PSRAM capacity: 8 MB
- Physical QSPI Flash: 16 MB

### Connectivity

#### Wireless

- 2.4 GHz Wi-Fi

#### Wired interface

- USB-C (native ESP32-S3 USB Serial/JTAG console and flashing)
- Expandable storage: TF card via 1-bit SDMMC

### Inputs

#### Sensors

- Accelerometer: SC7A20H 3-axis accelerometer (I2C, no gyroscope)

#### Controls

- Capacitive touch: CST836U 2-point capacitive touch panel (I2C)
- Keys: Three capacitive key zones (`KEY1`, `KEY2`, `KEY3`) and CW32L010 PMU power key

### Outputs

#### Display

- Display controller/panel: E0470 4.7-inch monochrome e-paper, 16 gray levels, 16-bit parallel LCD peripheral
- Display size: 4.7-inch e-paper
- Native panel width: 1216 × 684 px (native landscape)
- Native panel height: 1216 × 684 px (native landscape)

#### Audio output

- Buzzer: Onboard buzzer (PWM via LEDC)

### Power

- PMU: CW32L010 custom I2C PMU storing factory-calibrated panel VCOM
- EPD power: SY7636A EPD PMIC controlled via FCA9555 IO expander

### Pins and signals

| Function | Hardware | Bus | Signals | Constraints |
| --- | --- | --- | --- | --- |
| I2C bus | CST836U (0x15), SC7A20H (0x19), FCA9555, CW32L010 (0x2A), SY7636A (0x62) | I2C0, 400 kHz | SCL=40, SDA=39 | SY7636A NACKs while EPD rails are disabled |
| Display | E0470 4.7" EPD | 16-bit parallel LCD | D0..D15=4..18,45; XLE=3, XSTL=46, XCL=21, SPV=47, CKV=48 | Keep `WHOLE_ARCHIVE` on `read_pico` for Flash HPM; read PMU VCOM after `read_pico_init()` |
| Interrupts | FCA9555 INT#, CST836U INT#, SC7A20H INT1 | GPIO | IOE=41, TP=43, ACCEL=1 | GPIO41 is light-sleep wake source |
| TF card | microSD / TF slot | 1-bit SDMMC | CLK=38, CMD=42, D0=44 | Card detect is on FCA9555 Port-0 |
| Buzzer | Onboard buzzer | PWM | GPIO2 | Driven via `pwm_audio` / LEDC |

## Specifications

### Controller

| Fact | Type | Value | Unit | Status | Source | Assertion / reason |
| --- | --- | --- | --- | --- | --- | --- |
| Main controller (`mcu`) | string | ESP32-S3 | — | documented | [device-notes][device-notes] | Main controller: {value} |
| PSRAM capacity (`psram`) | integer | 8 | MB | documented | [device-notes][device-notes] | PSRAM capacity: {value} MB |
| Physical QSPI flash (`flash`) | integer | 16 | MB | documented | [device-notes][device-notes] | Physical QSPI Flash: {value} MB |

### Connectivity

| Fact | Type | Value | Unit | Status | Source | Assertion / reason |
| --- | --- | --- | --- | --- | --- | --- |
| Wi-Fi (`wifi`) | string | 2.4 GHz Wi-Fi | — | documented | [device-notes][device-notes] | - {value} |

### Inputs

| Fact | Type | Value | Unit | Status | Source | Assertion / reason |
| --- | --- | --- | --- | --- | --- | --- |
| Touch (`touch`) | string | CST836U | — | documented | [device-notes][device-notes] | Capacitive touch: {value} |
| Accelerometer (`accel`) | string | SC7A20H | — | documented | [device-notes][device-notes] | Accelerometer: {value} |
| Keys (`keys`) | string | Three capacitive key zones | — | documented | [device-notes][device-notes] | Keys: {value} |

### Outputs

| Fact | Type | Value | Unit | Status | Source | Assertion / reason |
| --- | --- | --- | --- | --- | --- | --- |
| Display (`display`) | string | E0470 | — | documented | [device-notes][device-notes] | Display controller/panel: {value} |
| Display size (`display_size`) | number | 4.7 | inch | documented | [device-notes][device-notes] | Display size: {value}-inch e-paper |
| Native panel width (`display_width`) | integer | 1216 | px | documented | [device-notes][device-notes] | Native panel width: {value} × 684 px |
| Native panel height (`display_height`) | integer | 684 | px | documented | [device-notes][device-notes] | Native panel height: 1216 × {value} px |
| Buzzer (`buzzer`) | string | Onboard buzzer | — | documented | [device-notes][device-notes] | Buzzer: {value} |

### Power

| Fact | Type | Value | Unit | Status | Source | Assertion / reason |
| --- | --- | --- | --- | --- | --- | --- |
| PMU (`pmu`) | string | CW32L010 | — | documented | [device-notes][device-notes] | PMU: {value} |
| EPD PMIC (`epd_pmic`) | string | SY7636A | — | documented | [device-notes][device-notes] | EPD power: {value} |

### Accessories

| Fact | Type | Value | Unit | Status | Source | Assertion / reason |
| --- | --- | --- | --- | --- | --- | --- |
| Accessories (`accessories`) | string | — | — | unknown | — | No independently sourced accessory bundle specification. |

## Intent routing

| Intent | Covers | Reference | Target |
| --- | --- | --- | --- |
| Refresh the 16-gray display | Native 1216×684 4bpp GC16/GL16 and 1bpp mono DU updates, PMU VCOM boot read, underrun fallback | [display-refresh.md](reference/display-refresh.md) | `bsp_epd_init`, `bsp_epd_update_gray16`, `bsp_epd_update_mono`; example `epd_hello` |
| Track upstream provenance & licenses | Pinned MindReset `read_pico_firmware` commit `6a247cc9` component origins and Apache-2.0 / LGPL-3.0-or-later notices | [provenance.md](reference/provenance.md) | None |

## Limitations

- Physical board revision, PMU firmware version, and on-device thermal margin at 120 MHz Flash/PSRAM remain `unknown` until verified on an identified hardware unit.
- `SC7A20H` provides 3-axis acceleration only and has no gyroscope; posture algorithms must not synthesize gyro readings.
- Factory panel VCOM is stored in the CW32L010 PMU and is read-only for normal applications; never expose VCOM calibration writes or SY7636A voltage/waveform tuning in application features.
- Only `epd_hello` is registered as an initial Target example; standalone touch, accelerometer, PMU power, and sleep examples are not yet registered in `target.json`.

## Source conflicts

| Source | Resolution |
| --- | --- |
| [provenance][provenance] | Upstream `docs/ONBOARDING.md` shows an older 2 MB factory app + SPIFFS partition example, whereas the pinned `partitions_16M.csv` at commit `6a247cc9` defines a `0x400000` factory app and `0x500000` FAT storage partition. Follow `partitions_16M.csv` (copied as `targets/examples/epd_hello/partitions.csv`). |

## Physical acceptance

### Preconditions

Identify the actual Read Pico unit, board revision, PMU firmware version, Flash chip ID, serial port, and authorized write scope. Never run full-chip erase, TF formatting, PMU firmware updates, or factory VCOM writes during application verification.

### identity

- Interfaces: none
- Source: [target][target]

Record board identity, Flash chip ID, PMU firmware version, factory VCOM status, connected serial port, and approved write scope.

Expected: Identity and serial telemetry match Read Pico hardware and are recorded cleanly.

### recovery

- Interfaces: none
- Source: [target][target]

Power-cycle/reset the device after running `epd_hello`.

Expected: Device boots cleanly and remains responsive over USB Serial/JTAG.

### epd-hello

- Interfaces: display
- Source: [target][target]

Run `epd_hello` under the confirmed write scope and observe the physical display.

Expected: 16-gray ladder with asymmetric corner markers (GC16), followed by a 1-bit checkerboard (DU), then restored 16-gray ladder with rails powered off.

## Sources

- [device-notes][device-notes]
- [upstream-repo][upstream-repo]
- [upstream-onboarding][upstream-onboarding]
- [Read Pico documentation][docs-official]
- [Target README][readme]
- [Target manifest][target]
- [Native pin definitions][bsp-pins]
- [Display API contract][epd-api]
- [Upstream provenance][provenance]
- [Display refresh guide][guide-display-refresh]

[device-notes]: AGENTS.md#specs
[upstream-repo]: https://github.com/MindReset/read_pico_firmware/tree/6a247cc94420b85c650b32a6b2c063a360070eee
[upstream-onboarding]: https://github.com/MindReset/read_pico_firmware/blob/6a247cc94420b85c650b32a6b2c063a360070eee/docs/ONBOARDING.md
[docs-official]: https://dot.mindreset.tech/docs/read_0
[readme]: targets/README.md
[target]: targets/target.json
[bsp-pins]: targets/bsp/include/bsp_pins.h
[epd-api]: targets/bsp/include/bsp_epd.h
[provenance]: reference/provenance.md
[guide-display-refresh]: reference/display-refresh.md
