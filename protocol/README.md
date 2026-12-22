# PaperCrate Wi-Fi Protocol (v2)

This directory defines the HTTP/WebSocket control protocol and binary e-ink framebuffer contract between `mac-bridge` and PaperCrate ESP32-S3 devices.

- **Full Specification**: [`spec.md`](spec.md)

## Overview

- **Discovery**: mDNS `_papercrate._tcp.local` (port `8787`) and NVS-saved Mac LAN IP from the `PaperCrate-Setup` SoftAP captive portal.
- **Control & State Channel**:
  - HTTP polling & commands (`GET /api/health`, `GET /api/capabilities`, `POST /api/cmd`)
  - WebSocket push channel (`ws://<host>:8787/ws`)
- **Display Profiles**:
  - `reterminal-sticky-v1` (default): `480×800` wire layout, `mono` (`48,000 B`, 1 bpp) & `gray4` (`96,000 B`, 2 bpp)
  - `read-pico-v1`: `1216×684` wire layout, `mono` (`103,968 B`, 1 bpp) & `gray16` (`415,872 B`, 4 bpp)
