/*
 * Copyright (c) 2026 CodeCraft AI Hardware contributors.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Read Pico (ESP32-S3) pin assignments.
 * Sources:
 * - MindReset/read_pico_firmware@6a247cc94420b85c650b32a6b2c063a360070eee README.md
 * - components/read_pico/read_pico_board.c & components/read_pico/Kconfig
 */
#pragma once

/* Shared board I2C bus (400 kHz: CST836U 0x15, SC7A20H 0x19, FCA9555, CW32L010 0x2A, SY7636A 0x62) */
#define BSP_PIN_I2C_SCL       40
#define BSP_PIN_I2C_SDA       39

/* 16-bit parallel LCD interface to E0470 4.7-inch e-paper panel */
#define BSP_PIN_EPD_D0        4
#define BSP_PIN_EPD_D1        5
#define BSP_PIN_EPD_D2        6
#define BSP_PIN_EPD_D3        7
#define BSP_PIN_EPD_D4        8
#define BSP_PIN_EPD_D5        9
#define BSP_PIN_EPD_D6        10
#define BSP_PIN_EPD_D7        11
#define BSP_PIN_EPD_D8        12
#define BSP_PIN_EPD_D9        13
#define BSP_PIN_EPD_D10       14
#define BSP_PIN_EPD_D11       15
#define BSP_PIN_EPD_D12       16
#define BSP_PIN_EPD_D13       17
#define BSP_PIN_EPD_D14       18
#define BSP_PIN_EPD_D15       45

#define BSP_PIN_EPD_XLE       3
#define BSP_PIN_EPD_XSTL      46
#define BSP_PIN_EPD_XCL       21
#define BSP_PIN_EPD_SPV       47
#define BSP_PIN_EPD_CKV       48

/* Interrupts */
#define BSP_PIN_IOE_INT       41  /* FCA9555 INT# (active low, light-sleep wake) */
#define BSP_PIN_TP_INT        43  /* CST836U INT# (open-drain, active low) */
#define BSP_PIN_ACCEL_INT1    1   /* SC7A20H INT1 */

/* 1-bit SDMMC TF card */
#define BSP_PIN_SD_CLK        38
#define BSP_PIN_SD_CMD        42
#define BSP_PIN_SD_D0         44

/* Onboard buzzer */
#define BSP_PIN_BUZZER        2
