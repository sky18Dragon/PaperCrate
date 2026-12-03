# PaperCrate

An e-ink desktop music frame and personal record shelf for **Seeed Studio reTerminal Sticky**, synced over Wi-Fi with **NetEase Cloud Music** on macOS.

## Overview

- **Hardware Target**: `esp-idf/reterminal-sticky` (ESP32-S3, 8 MB Octal PSRAM, 3.97" 800×480 4-level grayscale EPD, GT911 touch, LSM6DS3TR-C 6-axis IMU, 3 physical buttons, buzzer, BQ27220 fuel gauge)
- **Primary Mode**: USB-C powered always-on desktop ornament (retains battery fallback and AI-key 2s deep sleep)
- **Posture Control**: Landscape → Play, Portrait → Pause, Flat → Hold state; physical tilt pulse → switch album
- **Browsing**: Touch horizontal swipe + physical tilt across **Personal Record Shelf** (`/album/sublist`, primary) and **Recent Listening** (`/record/recent/album`, secondary), with 2-second dwell auto-play
- **Display Strategy**: 1-bit Floyd-Steinberg dithered fast refresh while browsing; 4-level grayscale (`gray4`) full refresh when settled

## Repository Structure

```text
PaperCrate/
├── firmware/     # Exported CodeCraft ESP-IDF v6.0.2 project (project.yaml, codecraft.lock, bsp/, main/)
├── mac-bridge/   # macOS companion daemon & PoC scripts (media-control, NetEase API, cover pipeline)
├── protocol/     # Wi-Fi WebSocket/HTTP JSON + binary bitmap frame specs
└── docs/         # Requirements, PoC reports, hardware calibration & acceptance records
```

## Git Branch Workflow

- `main`: Verified stable releases (`v0.1.0-poc`, `v0.2.0`, ...)
- `develop`: Integration branch for tested features
- `spike/*`: Pre-implementation technical feasibility spikes (M0 PoCs)
- `feat/*`, `fix/*`: Scoped feature and bugfix branches created from and merged back into `develop`

## Roadmap

- **M0**: Repo/branch initialization + Mac NetEase Music PoCs + Sticky hardware panel/IMU PoC
- **M1**: Sticky drivers (power latch, GT911 touch, shared I2C1 IMU/BQ27220, dual-mode EPD) & posture state machine
- **M2**: Mac background bridge service (MediaRemote, `/album/sublist`, `/record/recent/album`, cover dithering/gray4, WS/HTTP + mDNS)
- **M3**: End-to-end Wi-Fi sync, PSRAM cover cache, landscape/portrait UI & dwell auto-play
- **M4**: On-device threshold tuning, reliability polish & acceptance evidence
