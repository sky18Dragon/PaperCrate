# PaperCrate Wi-Fi Protocol (Draft)

Planned transport between `reTerminal Sticky` and `mac-bridge`:
- **Discovery**: mDNS (`_papercrate._tcp.local`) with manual IP fallback.
- **Control & State Channel**: WebSocket JSON events (`now_playing`, `shelf_update`, `cmd_play`, `cmd_pause`, `cmd_play_album`, `cmd_switch_shelf`).
- **Bitmap Transfer**: HTTP binary endpoints serving pre-rendered:
  - 1-bit packed framebuffer/cover slice (`1 bpp`, MSB first, `1=white`, `0=black`)
  - 4-level grayscale (`2 bpp`, MSB first, `0=black .. 3=white`)

Exact schema and binary framing will be finalized after M0 PoC validation.
