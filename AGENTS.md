# PaperCrate Repository Guide

## Device-aware development

Read the current branch and worktree before making changes. Preserve existing edits.
This repository contains separate firmware workspaces and a shared Mac bridge:

- **Sticky application**: [firmware/project.yaml](firmware/project.yaml) and [firmware/AGENTS.md](firmware/AGENTS.md) (`esp-idf/reterminal-sticky`, ESP-IDF `6.0.2`).
- **Read Pico application**: [firmware-read-pico/project.yaml](firmware-read-pico/project.yaml) and [firmware-read-pico/AGENTS.md](firmware-read-pico/AGENTS.md) (`esp-idf/read-pico`, ESP-IDF `6.1`). Keep its toolchain, lockfile, and build outputs strictly separate from Sticky.
- **Shared behavior & protocol**: [protocol/spec.md](protocol/spec.md) and the actual client/server implementation in [mac-bridge/](mac-bridge/).
- **Device facts**: The selected workspace's Device `AGENTS.md` and cited native sources.

### Isolation and hardware rules

- Keep each device's SDK, source lock, and build outputs separate. Do not globally upgrade Sticky's ESP-IDF `6.0.2` toolchain or change the Sticky Target to represent Read Pico.
- Display profiles must define dimensions, stride, gray levels, packing, rotation, and payload size. Preserve the legacy Sticky protocol (`mono` 48,000 B / `gray4` 96,000 B) and include profile identity and packing version in render caches.
- Read Pico (`SC7A20H`) has no gyroscope; never synthesize or zero-fill gyro readings to reuse the 6-axis Sticky posture path. Use a dedicated accelerometer-only stability path.
- Preserve the official Read Pico PMU/VCOM lifecycle (`read_pico_init()` followed by reading factory VCOM from the CW32L010 PMU). Application features must never expose VCOM, SY7636A voltage, or waveform tuning/calibration writes.
- Do not copy Sticky pin assignments, power latches, or wake GPIOs to Read Pico.
- Keep private application code, account credentials, and unsanitized logs out of public hardware reference repositories (`codecraft-ai-hardware`) and external indexing services.
- Report host checks, native builds, transfer, boot, and physical acceptance separately. Device writes require an identified unit/port and explicit authorization. Builds and local commits do not authorize flashing, full-chip erase, publishing, or merging.
