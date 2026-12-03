<p align="right"><strong>English</strong> · <a href="README.zh_CN.md">简体中文</a></p>

# esp-idf/read-pico

Device knowledge: [AGENTS.md](../AGENTS.md). Hardware facts are maintained there and in its references.

Build/check: `codecraft validate --target esp-idf/read-pico` from the repository root.

See `target.json` for examples, native interface references and exact toolchain selection. Build results and device observations are separate.

BSP public headers live in `bsp/include/`; implementation and private headers live in `bsp/src/`. Each example has its own `bsp.cmake` and managed dependency manifest. Exported projects include that example’s selected interfaces and source closure.

## Target implementation

Upstream provenance and display refresh notes are documented in [reference/provenance.md](../reference/provenance.md) and [reference/display-refresh.md](../reference/display-refresh.md).

`examples/epd_hello/sdkconfig.defaults` configures 120 MHz flash/PSRAM timing tied to the onboard flash part (`ZB25VQ128`) as in the pinned upstream `read_pico_firmware@6a247cc9` defaults.

Build (ESP-IDF v6.1):

```bash
source ~/.espressif/v6.1/esp-idf/export.sh
codecraft validate --target esp-idf/read-pico
```

## Toolchain

The executable version declaration in `target.json` requires ESP-IDF 6.1 for esp32s3. Activate that SDK before building.

In an exported application, use `codecraft build-project .`; reference-repository validation commands do not replace application lock checks.
